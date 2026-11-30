//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_inverse_operator.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Tests mne_inverse_operator, mne_compute_mne and mne_inverse_pipeline against MNE-Python and MNE-C.
 *
 *           The tools run as subprocesses on the sample data of mne-cpp-test-data. Their operators and source
 *           estimates are compared with mne.minimum_norm (data/inverse_oracle.json, written by
 *           data/make_inverse_oracle.py) and, when the MNE sample data set is present, with the inverse operators
 *           MNE-C made for it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/core/channel_name.h>
#include <mne/core/evoked.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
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

// The tools write float32 STC files; MNE-Python and MNE-CPP agree to about 1e-7 of the largest value
constexpr double kStcTolerance = 1e-5;
// Singular values and noise normalisation of the operators agree to about 1e-7 relative
constexpr double kOperatorTolerance = 1e-5;
// MNE-C's inverse operators of the sample data set, see testInverseOperatorMatchesMneC
constexpr double kMneCTolerance = 1e-3;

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

/** The two hemispheres of a source estimate the tools write as <prefix>-lh.stc and <prefix>-rh.stc. */
struct StcPair
{
    InvSourceEstimate lh;
    InvSourceEstimate rh;

    /** The row of a source in its hemisphere's data, -1 if the estimate does not have it. */
    Index row(int hemi, int vertex) const
    {
        const VectorXi& vertices = hemi == 0 ? lh.vertices : rh.vertices;
        for (Index i = 0; i < vertices.size(); ++i) {
            if (vertices(i) == vertex)
                return i;
        }
        return -1;
    }

    double value(int hemi, int vertex, Index col) const
    {
        const Index r = row(hemi, vertex);
        return r < 0 ? std::nan("") : (hemi == 0 ? lh.data(r, col) : rh.data(r, col));
    }
};

bool readStcPair(const QString& prefix, StcPair& pair)
{
    auto lh = InvSourceEstimate::read((prefix + "-lh.stc").toStdU16String());
    auto rh = InvSourceEstimate::read((prefix + "-rh.stc").toStdU16String());
    if (!lh || !rh)
        return false;
    pair.lh = std::move(*lh);
    pair.rh = std::move(*rh);
    return true;
}

/** The largest difference to an oracle case, relative to the largest oracle value; values maps the estimate. */
double stcError(const StcPair& stc, const JsonValue& oracleCase, const std::function<double(double)>& values = {})
{
    const JsonArray& vertices = oracleCase["vertices"].to_array();
    const JsonArray& hemis = oracleCase["hemis"].to_array();
    const JsonArray& expected = oracleCase["values"].to_array();
    const std::vector<double> cols = doubles(oracleCase["cols"]);
    double maxError = 0.0;
    double maxValue = 0.0;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const std::vector<double> row = doubles(expected[i]);
        for (std::size_t j = 0; j < cols.size(); ++j) {
            double got = stc.value(hemis[i].to_int(), vertices[i].to_int(), static_cast<Index>(cols[j]));
            if (values)
                got = values(got);
            if (std::isnan(got))
                return std::numeric_limits<double>::infinity();
            maxError = std::max(maxError, std::abs(got - row[j]));
            maxValue = std::max(maxValue, std::abs(row[j]));
        }
    }
    return maxValue > 0.0 ? maxError / maxValue : maxError;
}

/** Splits a text file into its non-empty lines that are not comments. */
std::vector<QStringList> dataLines(const QString& path, bool keepComments = false)
{
    std::vector<QStringList> lines;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return lines;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.isEmpty() || (!keepComments && line.startsWith('#')))
            continue;
        lines.push_back(line.split('\t'));
    }
    return lines;
}

} // namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestToolInverseOperator : public QObject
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
    QString m_sCovFile;
    QString m_sFwdFile;
    QString m_sInvFile;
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

    /** Runs mne_compute_mne with the inverse operator of initTestCase and reads its STC pair. */
    bool computeMne(const QString& name, const QStringList& args, StcPair& stc)
    {
        const Result result = run("mne_compute_mne", QStringList{"--inv", m_sInvFile, "--out", scratch(name)} + args);
        if (result.exitCode != 0) {
            qWarning().noquote() << result.output;
            return false;
        }
        return readStcPair(scratch(name), stc);
    }

    /** Compares an operator file with an oracle operator: channels, sources, singular values, noise normalisation. */
    void compareOperator(const QString& invFile, const char* key)
    {
        auto read = MNEInverseOperator::read(invFile.toStdU16String());
        QVERIFY2(read.has_value(), qPrintable(invFile));
        const MNEInverseOperator& inv = *read;
        const JsonValue& expected = m_oracle["operators"][key];
        QCOMPARE(inv.nchan, expected["nchan"].to_int());
        QCOMPARE(inv.nsource, expected["nsource"].to_int());

        std::vector<double> sing(inv.sing.data(), inv.sing.data() + inv.sing.size());
        std::ranges::sort(sing, std::greater<>());
        const std::vector<double> expectedSing = doubles(expected["sing"]);
        const auto rank = std::ranges::count_if(sing, [&sing](double s) { return s > 1e-6 * sing.front(); });
        QCOMPARE(static_cast<std::size_t>(rank), expectedSing.size());
        for (std::size_t i = 0; i < expectedSing.size(); ++i)
            QVERIFY2(std::abs(sing[i] - expectedSing[i]) <= kOperatorTolerance * expectedSing.front(), qPrintable(QString("%1: singular value %2").arg(key).arg(i)));

        // dSPM noise normalisation for the nave of set 1 and lambda2 = 1/9, at the oracle's sources
        const MNEInverseOperator prepared = inv.prepare_inverse_operator(m_oracle["nave"].to_int(), 1.0f / 9.0f, true, false);
        const std::vector<VectorXi> vertno = inv.src.get_vertno();
        const JsonValue& rows = m_oracle["stc"]["mne"];
        const JsonArray& vertices = rows["vertices"].to_array();
        const JsonArray& hemis = rows["hemis"].to_array();
        const std::vector<double> noiseNorm = doubles(expected["noise_norm"]);
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const int hemi = hemis[i].to_int();
            const VectorXi& verts = vertno[static_cast<std::size_t>(hemi)];
            const auto* found = std::find(verts.data(), verts.data() + verts.size(), vertices[i].to_int());
            QVERIFY(found != verts.data() + verts.size());
            const Index row = (hemi == 0 ? 0 : vertno[0].size()) + (found - verts.data());
            const double got = prepared.noisenorm.coeff(row, row);
            QVERIFY2(std::abs(got - noiseNorm[i]) <= kOperatorTolerance * noiseNorm[i], qPrintable(QString("%1: noise norm of source %2: %3 vs %4").arg(key).arg(row).arg(got).arg(noiseNorm[i])));
        }
    }

    /** Writes an MNA project of IPC nodes; each node is {id, args, after}. */
    QString writeProject(const QString& name, const std::vector<std::array<QString, 3>>& nodes, const QString& check = "exit_code == 0") const
    {
        JsonArray pipeline;
        for (const auto& [id, args, after] : nodes) {
            JsonObject node;
            node["id"] = id.toStdString();
            node["op_type"] = "ipc_command";
            node["exec_mode"] = "ipc";
            JsonObject attributes;
            attributes["command"] = "mne_compute_mne";
            attributes["inv"] = m_sInvFile.toStdString();
            node["attributes"] = attributes;
            node["ipc_command"] = toolPath("mne_compute_mne").toStdString();
            JsonArray ipcArgs;
            for (const QString& arg : args.split(' '))
                ipcArgs.push_back(arg.toStdString());
            node["ipc_args"] = ipcArgs;
            JsonArray inputs;
            if (!after.isEmpty()) {
                JsonObject input;
                input["name"] = "previous";
                input["data_kind"] = "custom";
                input["direction"] = "input";
                input["source_node"] = after.toStdString();
                input["source_port"] = "exit_code";
                inputs.push_back(input);
            }
            node["inputs"] = inputs;
            JsonArray outputs;
            for (const char* port : {"stdout", "stderr", "exit_code"}) {
                JsonObject output;
                output["name"] = port;
                output["data_kind"] = "custom";
                output["direction"] = "output";
                outputs.push_back(output);
            }
            node["outputs"] = outputs;
            JsonObject checkJson;
            checkJson["id"] = "succeeded";
            checkJson["phase"] = "post";
            checkJson["expression"] = check.toStdString();
            checkJson["severity"] = "error";
            checkJson["description"] = "the tool succeeded";
            JsonObject verification;
            verification["checks"] = JsonArray{JsonValue(checkJson)};
            node["verification"] = verification;
            pipeline.push_back(node);
        }
        JsonObject project;
        project["mna_version"] = "1.0";
        project["name"] = name.toStdString();
        project["pipeline"] = pipeline;
        const QString path = scratch(name + ".mna");
        std::ofstream(path.toStdString()) << JsonDocument(project).to_json(JsonDocument::Indented);
        return path;
    }

private slots:
    void initTestCase();

    void testInverseOperatorMatchesPython();
    void testInverseOperatorVariantsMatchPython();
    void testInverseOperatorRejectsBadInput();
    void testInverseOperatorMatchesMneC();

    void testComputeMneMatchesPython_data();
    void testComputeMneMatchesPython();
    void testComputeMneTextOutputs();
    void testComputeMnePostProcessing();
    void testComputeMneDefaultNames();
    void testComputeMneRejectsBadInput();

    void testPipelineMatchesPython();
    void testPipelineRejectsInvalidProjects();
};

//=============================================================================================================

void TestToolInverseOperator::initTestCase()
{
    const QString binDir = QCoreApplication::applicationDirPath();
    m_sBinDir = binDir + "/../bin";
    m_sTestData = binDir + "/../resources/data/mne-cpp-test-data/";
    m_sAveFile = m_sTestData + "MEG/sample/sample_audvis-ave.fif";
    m_sCovFile = m_sTestData + "MEG/sample/sample_audvis-cov.fif";
    const QString fwdFile = m_sTestData + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    for (const QString& file : {m_sAveFile, m_sCovFile, fwdFile}) {
        if (!QFile::exists(file))
            QSKIP(qPrintable("Test data not available: " + file));
    }
    for (const char* tool : {"mne_inverse_operator", "mne_compute_mne", "mne_inverse_pipeline"}) {
        if (!QFile::exists(toolPath(tool)))
            QSKIP(qPrintable(QString("Tool not built: ") + tool));
    }
    QVERIFY(m_scratch.isValid());
    m_oracle = readJson(fixture("inverse_oracle.json"));
    QVERIFY(m_oracle["operators"].is_object());

    // The forward solution under a name ending in -fwd.fif, so the operator gets the default name <base>-inv.fif.
    // --proj is ignored because the noise covariance has projectors of its own.
    m_sFwdFile = scratch("sample_audvis-meg-eeg-oct-6-fwd.fif");
    QVERIFY(QFile::copy(fwdFile, m_sFwdFile)); // QFile::link writes a .lnk shortcut on Windows, which no reader opens
    const Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", m_sCovFile, "--proj", fixture("pca-proj.fif")});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(result.output.contains("ignoring --proj files"));
    m_sInvFile = scratch("sample_audvis-meg-eeg-oct-6-inv.fif");
    QVERIFY2(QFile::exists(m_sInvFile), qPrintable(result.output));
}

//=============================================================================================================
// mne_inverse_operator
//=============================================================================================================

void TestToolInverseOperator::testInverseOperatorMatchesPython()
{
    compareOperator(m_sInvFile, "meg_eeg");
}

//=============================================================================================================

void TestToolInverseOperator::testInverseOperatorVariantsMatchPython()
{
    const QString badFile = scratch("bad.txt");
    {
        std::ofstream bad(badFile.toStdString());
        bad << "# bad channels\n\nEEG 001\n";
    }

    // MEG only, fixed orientation, no depth weighting; a missing --proj file is reported and skipped
    Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", m_sCovFile, "--meg", "--fixed", "--nodepth", "--proj", scratch("missing-proj.fif"), "--inv", scratch("meg-fixed-inv.fif")});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(result.output.contains("Could not open projection file"));
    compareOperator(scratch("meg-fixed-inv.fif"), "meg_fixed_nodepth");

    // EEG only, diagonal noise covariance, --reg, a bad channel from a file (a missing file is skipped)
    result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", m_sCovFile, "--eeg", "--diagnoise", "--reg", "0.05", "--depth", "--bad", badFile, "--bad", scratch("missing.bad"), "--inv", scratch("eeg-diag-inv.fif")});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(result.output.contains("Could not open bad channel file"));
    compareOperator(scratch("eeg-diag-inv.fif"), "eeg_diag_reg");

    // A diagonal covariance file without projectors: the projectors come from --proj, the average reference is added
    result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", fixture("diag-noproj-cov.fif"), "--proj", fixture("pca-proj.fif"), "--diagnoise", "--inv", scratch("proj-diag-inv.fif")});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(result.output.contains("Adding average EEG reference projector"));
    compareOperator(scratch("proj-diag-inv.fif"), "proj_file_diag");
}

//=============================================================================================================

void TestToolInverseOperator::testInverseOperatorRejectsBadInput()
{
    QCOMPARE(run("mne_inverse_operator", {"--noisecov", m_sCovFile}).exitCode, 1);
    QCOMPARE(run("mne_inverse_operator", {"--fwd", m_sFwdFile}).exitCode, 1);
    QCOMPARE(run("mne_inverse_operator", {"--fwd", scratch("missing-fwd.fif"), "--noisecov", m_sCovFile}).exitCode, 1);
    const Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", scratch("missing-cov.fif"), "--meg"});
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.output.contains("Could not read noise covariance"));
}

//=============================================================================================================

void TestToolInverseOperator::testInverseOperatorMatchesMneC()
{
    // The sample data set ships inverse operators made by MNE-C's mne_inverse_operator with loose 0.2, depth 0.8 and
    // an unregularised noise covariance; MNE-Python's make_inverse_operator reproduces them to the same tolerance.
    const QString sample = QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/";
    if (!QFile::exists(sample + "sample_audvis-meg-oct-6-meg-inv.fif"))
        QSKIP("The MNE sample data set is not available");

    auto evokedRead = read_evoked((sample + "sample_audvis-ave.fif").toStdU16String(), 0);
    QVERIFY(evokedRead.has_value());
    const Evoked& evoked = *evokedRead;

    const std::vector<std::array<QString, 3>> cases = {
        {"sample_audvis-meg-oct-6-meg-inv.fif", "sample_audvis-meg-oct-6-fwd.fif", "--meg"},
        {"sample_audvis-meg-oct-6-meg-fixed-inv.fif", "sample_audvis-meg-oct-6-fwd.fif", "--meg --fixed"},
    };
    for (const auto& [mneC, fwd, options] : cases) {
        const QString out = scratch("mnec-" + mneC);
        const Result result = run("mne_inverse_operator", QStringList{"--fwd", sample + fwd, "--noisecov", sample + "sample_audvis-cov.fif", "--reg", "0", "--inv", out} + options.split(' '));
        QVERIFY2(result.exitCode == 0, qPrintable(result.output));

        auto ours = MNEInverseOperator::read(out.toStdU16String());
        auto theirs = MNEInverseOperator::read((sample + mneC).toStdU16String());
        QVERIFY(ours.has_value() && theirs.has_value());
        QCOMPARE(ours->nsource, theirs->nsource);
        QCOMPARE(ours->nchan, theirs->nchan);

        for (const char* method : {"MNE", "dSPM", "sLORETA"}) {
            InvMinimumNorm oursMn(*ours, 1.0f / 9.0f, method);
            InvMinimumNorm theirsMn(*theirs, 1.0f / 9.0f, method);
            const InvSourceEstimate a = oursMn.calculateInverse(evoked);
            const InvSourceEstimate b = theirsMn.calculateInverse(evoked);
            QCOMPARE(a.data.rows(), b.data.rows());
            const double error = (a.data - b.data).cwiseAbs().maxCoeff() / b.data.cwiseAbs().maxCoeff();
            QVERIFY2(error < kMneCTolerance, qPrintable(QString("%1 %2: %3").arg(mneC, method).arg(error)));
        }
    }
}

//=============================================================================================================
// mne_compute_mne
//=============================================================================================================

void TestToolInverseOperator::testComputeMneMatchesPython_data()
{
    QTest::addColumn<QString>("oracleCase");
    QTest::addColumn<QStringList>("args");

    const QString window = "--tmin 80 --tmax 120 --SIcurrents";
    QTest::newRow("MNE") << "mne" << (window + " --meas " + m_sAveFile).split(' ');
    QTest::newRow("sLORETA") << "sloreta" << (window + " --sLORETA --meas " + m_sAveFile).split(' ');
    QTest::newRow("dSPM baseline") << "dspm_baseline" << (window + " --spm --bmin -200 --bmax 0 --meas " + m_sAveFile).split(' ');
    QTest::newRow("dSPM baselines file") << "dspm_baseline" << (window + " --spm --nomatch --meas " + m_sAveFile + " --baselines " + fixture("baselines.txt")).split(' ');
    QTest::newRow("forward as data") << "fwd_mne" << QString("--SIcurrents --tmin 100 --tmax 102 --fwdamp 50 --fwd " + m_sTestData + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif").split(' ');
}

void TestToolInverseOperator::testComputeMneMatchesPython()
{
    QFETCH(QString, oracleCase);
    QFETCH(QStringList, args);
    StcPair stc;
    QVERIFY(computeMne(QString(QTest::currentDataTag()).replace(' ', '_'), args, stc));
    QCOMPARE(stc.lh.data.rows() + stc.rh.data.rows(), static_cast<Index>(m_oracle["nsource"].to_int()));
    const double error = stcError(stc, m_oracle["stc"][oracleCase.toStdString()]);
    QVERIFY2(error < kStcTolerance, qPrintable(QString("relative error %1").arg(error)));
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMneTextOutputs()
{
    // dSPM with label, snapshot, dipole and prediction outputs at the oracle's 13th window sample (101.6 ms)
    const JsonValue& dspm = m_oracle["stc"]["dspm"];
    const double pickMs = dspm["times"].to_array()[3].to_double() * 1000.0;
    const Index pickCol = static_cast<Index>(dspm["cols"].to_array()[3].to_int());
    const QString v1 = m_sTestData + "subjects/sample/label/lh.V1.label";
    // The vertices of lh.V1 read as a right-hemisphere label (its name starts with rh.)
    const QString rhLabel = scratch("rh.V1mirror.label");
    QVERIFY(QFile::copy(v1, rhLabel));
    StcPair stc;
    QVERIFY(computeMne("dspm", {"--meas", m_sAveFile, "--spm", "--SIcurrents", "--tmin", "80", "--tmax", "120", "--label", v1, "--label", rhLabel, "--label", scratch("missing.label"), "--labeltag", "v1", "--labelcoords", "--pick", QString::number(pickMs, 'f', 3), "--dip", scratch("dspm.dip"), "--diptime", QString::number(pickMs, 'f', 3), "--pred", scratch("dspm-pred.txt")}, stc));
    double error = stcError(stc, dspm);
    QVERIFY2(error < kStcTolerance, qPrintable(QString("relative error %1").arg(error)));

    // Label files: "# Time(ms):" header, then vertex x y z (mm) and the estimate per time point
    for (const auto& [file, hemi] : {std::pair{scratch("dspm-v1-lh.label"), 0}, std::pair{scratch("dspm-v1-rh.label"), 1}}) {
        const std::vector<QStringList> lines = dataLines(file, true);
        QVERIFY2(lines.size() > 10, qPrintable(file));
        QVERIFY(lines.front().front().startsWith("# Time(ms):"));
        QCOMPARE(lines.front().size() - 1, static_cast<qsizetype>(stc.lh.data.cols()));
        for (std::size_t i = 1; i < lines.size(); ++i) {
            const QStringList& line = lines[i];
            QCOMPARE(line.size(), 4 + static_cast<qsizetype>(stc.lh.data.cols()));
            for (Index t = 0; t < stc.lh.data.cols(); ++t) {
                const double expected = stc.value(hemi, line[0].toInt(), t);
                QVERIFY(std::abs(line[4 + t].toDouble() - expected) <= 1e-6 * std::abs(expected) + 1e-12);
            }
        }
    }

    // --pick: vertex and estimate per hemisphere at the nearest time point
    error = 0.0;
    for (const auto& [hemi, name] : {std::pair{0, "lh"}, std::pair{1, "rh"}}) {
        const std::vector<QStringList> lines = dataLines(scratch(QString("dspm-pick%1-%2.w").arg(std::lround(pickMs)).arg(name)));
        QCOMPARE(static_cast<Index>(lines.size()), hemi == 0 ? stc.lh.data.rows() : stc.rh.data.rows());
        for (const QStringList& line : lines)
            error = std::max(error, std::abs(line[1].toDouble() - stc.value(hemi, line[0].toInt(), pickCol)));
    }
    QVERIFY(error <= 1e-6 * stc.lh.data.cwiseAbs().maxCoeff());

    // --dip: position and normal of each source as MNE-Python reads them from the operator, and the estimate
    const std::vector<QStringList> dip = dataLines(scratch("dspm.dip"));
    QCOMPARE(static_cast<int>(dip.size()), m_oracle["nsource"].to_int());
    const JsonArray& vertices = dspm["vertices"].to_array();
    const JsonArray& hemis = dspm["hemis"].to_array();
    const JsonArray& rr = m_oracle["sources"]["rr"].to_array();
    const JsonArray& nn = m_oracle["sources"]["nn"].to_array();
    const int nLh = m_oracle["nsource_lh"].to_int();
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const int hemi = hemis[i].to_int();
        const Index row = stc.row(hemi, vertices[i].to_int()) + (hemi == 0 ? 0 : nLh);
        const QStringList& line = dip[static_cast<std::size_t>(row)];
        QCOMPARE(line[0].toInt(), vertices[i].to_int());
        const std::vector<double> pos = doubles(rr[i]);
        const std::vector<double> normal = doubles(nn[i]);
        for (int k = 0; k < 3; ++k) {
            QVERIFY(std::abs(line[1 + k].toDouble() - pos[static_cast<std::size_t>(k)]) < 1e-6);
            QVERIFY(std::abs(line[4 + k].toDouble() - normal[static_cast<std::size_t>(k)]) < 1e-5);
        }
        QVERIFY(std::abs(line[7].toDouble() - stc.value(hemi, vertices[i].to_int(), pickCol)) <= 1e-6 * std::abs(line[7].toDouble()) + 1e-12);
    }

    // --pred: the data the regularised model predicts, one row per inverse-operator channel
    auto inv = MNEInverseOperator::read(m_sInvFile.toStdU16String());
    QVERIFY(inv.has_value());
    const std::vector<QStringList> pred = dataLines(scratch("dspm-pred.txt"));
    QCOMPARE(static_cast<int>(pred.size()), inv->nchan);
    const JsonValue& predicted = m_oracle["predicted"];
    const JsonArray& channels = predicted["channels"].to_array();
    const JsonArray& values = predicted["values"].to_array();
    const std::vector<double> cols = doubles(predicted["cols"]);
    double maxError = 0.0;
    double maxValue = 0.0;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const int channel = channel_index(inv->noise_cov.names, channels[i].to_string());
        QVERIFY(channel >= 0);
        const std::vector<double> expected = doubles(values[i]);
        const QStringList& row = pred[static_cast<std::size_t>(channel)];
        for (std::size_t j = 0; j < cols.size(); ++j) {
            maxError = std::max(maxError, std::abs(row[static_cast<qsizetype>(cols[j])].toDouble() - expected[j]));
            maxValue = std::max(maxValue, std::abs(expected[j]));
        }
    }
    QVERIFY2(maxError < kStcTolerance * maxValue, qPrintable(QString("prediction error %1 of %2").arg(maxError).arg(maxValue)));
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMnePostProcessing()
{
    // The signed normal component of dSPM is the reference; it matches MNE-Python
    const QStringList base = {"--meas", m_sAveFile, "--tmin", "80", "--tmax", "120", "--method", "dSPM", "--picknormalcomp"};
    StcPair reference;
    QVERIFY(computeMne("normal", base + QStringList{"--SIcurrents", "--label", m_sTestData + "subjects/sample/label/lh.V1.label", "--labeltag", "tbt", "--labeltimebytime"}, reference));
    const double error = stcError(reference, m_oracle["stc"]["dspm_normal"]);
    QVERIFY2(error < kStcTolerance, qPrintable(QString("relative error %1").arg(error)));
    const Index nTimes = reference.lh.data.cols();

    // Time-by-time label layout: one row per time point (ms), one column per label source
    const std::vector<QStringList> rows = dataLines(scratch("normal-tbt-lh.label"));
    QCOMPARE(static_cast<Index>(rows.size()), nTimes);
    for (Index t = 0; t < nTimes; ++t)
        QVERIFY(std::abs(rows[static_cast<std::size_t>(t)][0].toDouble() - 1000.0 * (reference.lh.tmin + static_cast<double>(t) * reference.lh.tstep)) < 1e-3);
    const auto collapsed = [&reference, nTimes](int hemi, Index row, int mode) {
        const RowVectorXd x = (hemi == 0 ? reference.lh.data : reference.rh.data).row(row);
        if (mode == 1)
            return x.cwiseAbs().maxCoeff();
        if (mode == 2)
            return x.cwiseAbs().sum() / static_cast<double>(nTimes);
        return std::sqrt(x.squaredNorm() / static_cast<double>(nTimes));
    };
    const double referenceMax = std::max(reference.lh.data.cwiseAbs().maxCoeff(), reference.rh.data.cwiseAbs().maxCoeff());

    // --abs --collapse: the largest absolute value of each source, scaled to the default maximum of 50
    // --collapse1 --scaleby 2: twice the mean absolute value; --collapse2 --scaleto 20: the RMS scaled to 20
    struct Variant
    {
        const char* name;
        QStringList args;
        int mode;
    };
    const std::vector<Variant> variants = {{"absmax", {"--abs", "--collapse"}, 1}, {"l1", {"--collapse1", "--scaleby", "2"}, 2}, {"l2", {"--collapse2", "--scaleto", "20"}, 3}};
    for (const Variant& variant : variants) {
        StcPair stc;
        QVERIFY(computeMne(variant.name, base + variant.args, stc));
        QCOMPARE(stc.lh.data.cols(), nTimes);
        double maxCollapsed = 0.0;
        for (int hemi = 0; hemi < 2; ++hemi) {
            for (Index r = 0; r < (hemi == 0 ? reference.lh : reference.rh).data.rows(); ++r)
                maxCollapsed = std::max(maxCollapsed, collapsed(hemi, r, variant.mode));
        }
        const double factor = variant.mode == 1 ? 50.0 / maxCollapsed : variant.mode == 2 ? 2.0
                                                                                          : 20.0 / maxCollapsed;
        double worst = 0.0;
        for (int hemi = 0; hemi < 2; ++hemi) {
            const MatrixXd& data = (hemi == 0 ? stc.lh : stc.rh).data;
            for (Index r = 0; r < data.rows(); ++r) {
                const double expected = factor * collapsed(hemi, r, variant.mode);
                for (Index t = 0; t < nTimes; ++t)
                    worst = std::max(worst, std::abs(data(r, t) - expected));
            }
        }
        QVERIFY2(worst < 1e-5 * factor * referenceMax, qPrintable(QString("%1: %2").arg(variant.name).arg(worst)));
    }
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMneDefaultNames()
{
    // Without --out the estimate is named after the data: <base>-dspm[-set<n>]-<hemi>.stc and <fwd base>-fwd-mne
    const QString ave = scratch("evk-ave.fif");
    QVERIFY(QFile::copy(m_sAveFile, ave)); // QFile::link writes a .lnk shortcut on Windows, which no reader opens
    Result result = run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", ave, "--set", "1", "--spm", "--nave", "10", "--SIcurrents", "--tmin", "80", "--tmax", "120"});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    StcPair stc;
    QVERIFY(readStcPair(scratch("evk-dspm"), stc));
    const double error = stcError(stc, m_oracle["stc"]["dspm_nave10"]);
    QVERIFY2(error < kStcTolerance, qPrintable(QString("relative error %1").arg(error)));

    result = run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", ave, "--set", "2", "--tmin", "80", "--tmax", "90"});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(QFile::exists(scratch("evk-mne-set2-lh.stc")) && QFile::exists(scratch("evk-mne-set2-rh.stc")));

    result = run("mne_compute_mne", {"--inv", m_sInvFile, "--fwd", m_sFwdFile, "--sLORETA", "--tmin", "0", "--tmax", "1"});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(QFile::exists(scratch("sample_audvis-meg-eeg-oct-6-fwd-mne-lh.stc")));
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMneRejectsBadInput()
{
    QCOMPARE(run("mne_compute_mne", {"--meas", m_sAveFile}).exitCode, 1);
    QCOMPARE(run("mne_compute_mne", {"--inv", m_sInvFile}).exitCode, 1);
    QCOMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--method", "LCMV"}).exitCode, 1);
    QCOMPARE(run("mne_compute_mne", {"--inv", scratch("missing-inv.fif"), "--meas", m_sAveFile}).exitCode, 1);
    QCOMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", scratch("missing-ave.fif")}).exitCode, 1);
    QCOMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--fwd", scratch("missing-fwd.fif")}).exitCode, 1);
    // A file without evoked data
    QCOMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", fixture("pca-proj.fif")}).exitCode, 1);
}

//=============================================================================================================
// mne_inverse_pipeline
//=============================================================================================================

void TestToolInverseOperator::testPipelineMatchesPython()
{
    // Two mne_compute_mne nodes, the second after the first, each checked by its exit code
    const QString window = " --SIcurrents --tmin 80 --tmax 120 --meas " + m_sAveFile;
    const QString project = writeProject("two_estimates", {{"normal", "--inv {{inv}} --spm --picknormalcomp --out " + scratch("pipe-normal") + window, ""}, {"sloreta", "--inv {{inv}} --sLORETA --out " + scratch("pipe-sloreta") + window, "normal"}});

    Result result = run("mne_inverse_pipeline", {"--project", project, "--dry-run"});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(result.output.contains("Dry run complete. 2 nodes validated."));
    QVERIFY(!QFile::exists(scratch("pipe-normal-lh.stc")));

    result = run("mne_inverse_pipeline", {"--project", project});
    QVERIFY2(result.exitCode == 0, qPrintable(result.output));
    QVERIFY(result.output.contains("normal -> sloreta"));
    for (const auto& [prefix, oracleCase] : {std::pair{"pipe-normal", "dspm_normal"}, std::pair{"pipe-sloreta", "sloreta"}}) {
        StcPair stc;
        QVERIFY(readStcPair(scratch(prefix), stc));
        const double error = stcError(stc, m_oracle["stc"][oracleCase]);
        QVERIFY2(error < kStcTolerance, qPrintable(QString("%1: relative error %2").arg(prefix).arg(error)));
    }

    // A failing check stops the pipeline before the second node
    const QString failing = writeProject("failing", {{"broken", "--inv {{inv}} --method LCMV --meas " + m_sAveFile, ""}, {"after", "--inv {{inv}} --out " + scratch("never") + window, "broken"}});
    result = run("mne_inverse_pipeline", {"--project", failing});
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.output.contains("Pipeline stopped at node 'broken'"));
    QVERIFY(!QFile::exists(scratch("never-lh.stc")));

    result = run("mne_inverse_pipeline", {"--list-ops"});
    QCOMPARE(result.exitCode, 0);
    QVERIFY(result.output.contains("ipc_command"));
    QVERIFY(result.output.contains("make_inverse_operator"));
}

//=============================================================================================================

void TestToolInverseOperator::testPipelineRejectsInvalidProjects()
{
    QCOMPARE(run("mne_inverse_pipeline", {}).exitCode, 1);
    QCOMPARE(run("mne_inverse_pipeline", {"--project", scratch("missing.mna")}).exitCode, 1);

    const auto write = [this](const QString& name, const std::string& json) {
        const QString path = scratch(name);
        std::ofstream(path.toStdString()) << json;
        return path;
    };
    const QString empty = write("empty.mna", R"({"mna_version":"1.0","name":"empty","pipeline":[]})");
    Result result = run("mne_inverse_pipeline", {"--project", empty});
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.output.contains("pipeline is empty"));

    // An unregistered op and an input from a node that does not exist
    const QString invalid = write("invalid.mna", R"({"mna_version":"1.0","name":"invalid","pipeline":[{"id":"a","op_type":"no_such_op","inputs":[{"name":"x","data_kind":"custom","direction":"input","source_node":"ghost","source_port":"y"}],"outputs":[]}]})");
    result = run("mne_inverse_pipeline", {"--project", invalid});
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.output.contains("unregistered op type 'no_such_op'"));
    QVERIFY(result.output.contains("unknown source node 'ghost'"));

    // A built-in op this tool has no implementation of: it must not report success without running
    const QString internal = write("internal.mna", R"({"mna_version":"1.0","name":"internal","pipeline":[{"id":"load","op_type":"load_fiff_evoked","attributes":{"evoked_path":"x-ave.fif"},"inputs":[],"outputs":[{"name":"evoked","data_kind":"evoked","direction":"output"}]}]})");
    for (const QStringList& extra : {QStringList{}, QStringList{"--dry-run"}}) {
        result = run("mne_inverse_pipeline", QStringList{"--project", internal} + extra);
        QCOMPARE(result.exitCode, 1);
        QVERIFY(result.output.contains("has no implementation in mne_inverse_pipeline"));
    }
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestToolInverseOperator)
#include "test_tool_inverse_operator.moc"
