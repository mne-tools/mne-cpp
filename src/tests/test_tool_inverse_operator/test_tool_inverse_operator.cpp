//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_inverse_operator.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Tests inverse operators and estimates against MNE-Python and MNE-C, and validates CMNE, SSP and sensitivity requests.
 *
 *           The tools run as subprocesses on the sample data of mne-cpp-test-data. Their operators and source
 *           estimates are compared with mne.minimum_norm (data/inverse_oracle.json, written by
 *           data/make_inverse_oracle.py) and, when the MNE sample data set is present, with the inverse operators
 *           MNE-C made for it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/core/channel_name.h>
#include <mne/core/evoked.h>
#include <mne/inv/source_estimate.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/inv/inverse_operator.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/process.h>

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
#include <string_view>
#include <utility>
#include <vector>
#include <format>
#include <filesystem>
#include <chrono>
#include <sstream>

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
std::string fixture(const char* name)
{
    return std::string(DATA_DIR) + "/" + std::string(name);
}

// The tools write float32 STC files; MNE-Python and MNE-CPP agree to about 1e-7 of the largest value
constexpr double kStcTolerance = 1e-5;
// Singular values and noise normalisation of the operators agree to about 1e-7 relative
constexpr double kOperatorTolerance = 1e-5;
// MNE-C's inverse operators of the sample data set, see testInverseOperatorMatchesMneC
constexpr double kMneCTolerance = 1e-3;

JSONDocument readJson(const std::string& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

std::vector<double> doubles(const JSONValue& value)
{
    std::vector<double> result;
    const JSONArray& array = value.to_array();
    result.reserve(array.size());
    for (const JSONValue& v : array)
        result.push_back(v.to_double());
    return result;
}

/** The two hemispheres of a source estimate the tools write as <prefix>-lh.stc and <prefix>-rh.stc. */
struct StcPair
{
    SourceEstimate lh;
    SourceEstimate rh;

    /** The row of a source in its hemisphere's data, -1 if the estimate does not have it. */
    Index row(int hemi, int vertex) const
    {
        const std::vector<VertexIndex>& vertices = hemi == 0 ? lh.vertices : rh.vertices;
        const auto found = std::ranges::find(vertices, VertexIndex(vertex));
        return found == vertices.end() ? -1 : found - vertices.begin();
    }

    double value(int hemi, int vertex, Index col) const
    {
        const Index r = row(hemi, vertex);
        return r < 0 ? std::nan("") : (hemi == 0 ? lh.data(r, col) : rh.data(r, col));
    }
};

bool readStcPair(const std::string& prefix, StcPair& pair)
{
    auto lh = SourceEstimate::read((prefix + "-lh.stc"));
    auto rh = SourceEstimate::read((prefix + "-rh.stc"));
    if (!lh || !rh)
        return false;
    pair.lh = std::move(*lh);
    pair.rh = std::move(*rh);
    return true;
}

/** The largest difference to an oracle case, relative to the largest oracle value; values maps the estimate. */
double stcError(const StcPair& stc, const JSONValue& oracleCase, const std::function<double(double)>& values = {})
{
    const JSONArray& vertices = oracleCase["vertices"].to_array();
    const JSONArray& hemis = oracleCase["hemis"].to_array();
    const JSONArray& expected = oracleCase["values"].to_array();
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

/** The arguments of @p a followed by those of @p b, as QStringList::operator+(). */
mne::StringList operator+(mne::StringList a, const mne::StringList& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

/** Splits a text file into its non-empty lines that are not comments. */
std::vector<mne::StringList> dataLines(const std::string& path, bool keepComments = false)
{
    std::vector<mne::StringList> lines;
    std::ifstream file(mne::path_from_utf8(path));
    if (!file.is_open())
        return lines;
    std::string raw;
    while (std::getline(file, raw)) {
        const std::string line(mne::trimmed(raw));
        if (line.empty() || (!keepComments && line.starts_with('#')))
            continue;
        lines.push_back(mne::split(line, '\t'));
    }
    return lines;
}

} // namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestToolInverseOperator
{
private:
    struct Result
    {
        int exitCode = -1;
        std::string output;
    };

    std::string m_sBinDir;
    std::string m_sTestData;
    std::string m_sAveFile;
    std::string m_sCovFile;
    std::string m_sFwdFile;
    std::string m_sInvFile;
    mne::TemporaryDirectory m_scratch;
    JSONDocument m_oracle;

    std::string toolPath(const std::string& tool) const
    {
#ifdef _WIN32
        return m_sBinDir + "/" + tool + ".exe";
#else
        return m_sBinDir + "/" + tool;
#endif
    }

    Result run(const std::string& tool, const mne::StringList& args, int timeoutMs = 60000) const
    {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(timeoutMs);
        const mne::ProcessResult process = mne::test::run_process_merged(mne::path_from_utf8(toolPath(tool)), args, options);
        Result result;
        if (process.timed_out) {
            result.output = "timed out";
            return result;
        }
        result.output = process.std_out;
        result.exitCode = process.started && !process.crashed ? process.exit_code : -1;
        return result;
    }

    std::string scratch(const std::string& name) const
    {
        return mne::utf8_from_path(m_scratch.file_path(name));
    }

    /** Runs mne_compute_mne with the inverse operator of initTestCase and reads its STC pair. */
    bool computeMne(const std::string& name, const mne::StringList& args, StcPair& stc)
    {
        const Result result = run("mne_compute_mne", mne::StringList{"--inv", m_sInvFile, "--out", scratch(name)} + args);
        if (result.exitCode != 0) {
            mne::Log::warning("{}", result.output);
            return false;
        }
        return readStcPair(scratch(name), stc);
    }

    /** Compares an operator file with an oracle operator: channels, sources, singular values, noise normalisation. */
    void compareOperator(const std::string& invFile, const char* key)
    {
        auto read = InverseOperator::read(invFile);
        MNE_VERIFY2(read.has_value(), invFile);
        const InverseOperator& inv = *read;
        const JSONValue& expected = m_oracle["operators"][key];
        MNE_COMPARE(inv.nchan, expected["nchan"].to_int());
        MNE_COMPARE(inv.nsource, expected["nsource"].to_int());

        std::vector<double> sing(inv.sing.data(), inv.sing.data() + inv.sing.size());
        std::ranges::sort(sing, std::greater<>());
        const std::vector<double> expectedSing = doubles(expected["sing"]);
        const auto rank = std::ranges::count_if(sing, [&sing](double s) { return s > 1e-6 * sing.front(); });
        MNE_COMPARE(static_cast<std::size_t>(rank), expectedSing.size());
        for (std::size_t i = 0; i < expectedSing.size(); ++i)
            MNE_VERIFY2(std::abs(sing[i] - expectedSing[i]) <= kOperatorTolerance * expectedSing.front(), std::format("{}: singular value {}", key, i));

        // dSPM noise normalisation for the nave of set 1 and lambda2 = 1/9, at the oracle's sources
        const InverseOperator prepared = inv.prepare_inverse_operator(m_oracle["nave"].to_int(), 1.0f / 9.0f, true, false);
        const std::vector<std::vector<VertexIndex>> vertno = inv.src.get_vertno();
        const JSONValue& rows = m_oracle["stc"]["mne"];
        const JSONArray& vertices = rows["vertices"].to_array();
        const JSONArray& hemis = rows["hemis"].to_array();
        const std::vector<double> noiseNorm = doubles(expected["noise_norm"]);
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const int hemi = hemis[i].to_int();
            const std::vector<VertexIndex>& verts = vertno[static_cast<std::size_t>(hemi)];
            const auto found = std::ranges::find(verts, VertexIndex(vertices[i].to_int()));
            MNE_VERIFY(found != verts.end());
            const Index row = (hemi == 0 ? 0 : std::ssize(vertno[0])) + (found - verts.begin());
            const double got = prepared.noisenorm.coeff(row, row);
            MNE_VERIFY2(std::abs(got - noiseNorm[i]) <= kOperatorTolerance * noiseNorm[i], std::format("{}: noise norm of source {}: {} vs {}", key, row, got, noiseNorm[i]));
        }
    }

    /** Writes an MNA project of IPC nodes; each node is {id, args, after}. */
    std::string writeProject(const std::string& name, const std::vector<std::array<std::string, 3>>& nodes, const std::string& check = "exit_code == 0") const
    {
        JSONArray pipeline;
        for (const auto& [id, args, after] : nodes) {
            JSONObject node;
            node["id"] = id;
            node["op_type"] = "ipc_command";
            node["exec_mode"] = "ipc";
            JSONObject attributes;
            attributes["command"] = "mne_compute_mne";
            attributes["inv"] = m_sInvFile;
            node["attributes"] = attributes;
            node["ipc_command"] = toolPath("mne_compute_mne");
            JSONArray ipcArgs;
            for (const std::string& arg : mne::split(args, ' '))
                ipcArgs.push_back(arg);
            node["ipc_args"] = ipcArgs;
            JSONArray inputs;
            if (!after.empty()) {
                JSONObject input;
                input["name"] = "previous";
                input["data_kind"] = "custom";
                input["direction"] = "input";
                input["source_node"] = after;
                input["source_port"] = "exit_code";
                inputs.push_back(input);
            }
            node["inputs"] = inputs;
            JSONArray outputs;
            for (const char* port : {"stdout", "stderr", "exit_code"}) {
                JSONObject output;
                output["name"] = port;
                output["data_kind"] = "custom";
                output["direction"] = "output";
                outputs.push_back(output);
            }
            node["outputs"] = outputs;
            JSONObject checkJson;
            checkJson["id"] = "succeeded";
            checkJson["phase"] = "post";
            checkJson["expression"] = check;
            checkJson["severity"] = "error";
            checkJson["description"] = "the tool succeeded";
            JSONObject verification;
            verification["checks"] = JSONArray{JSONValue(checkJson)};
            node["verification"] = verification;
            pipeline.push_back(node);
        }
        JSONObject project;
        project["mna_version"] = "1.0";
        project["name"] = name;
        project["pipeline"] = pipeline;
        const std::string path = scratch(name + ".mna");
        std::ofstream(path) << JSONDocument(project).to_json(JSONDocument::Indented);
        return path;
    }

public:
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
    void testCmneModeRequirements();
    void testLabelSspRejectsInvalidSelection();
    void testSensitivityMapRejectsBadOutputOrMethod();

    void testPipelineMatchesPython();
    void testPipelineRejectsInvalidProjects();
};

//=============================================================================================================

void TestToolInverseOperator::initTestCase()
{
    const std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sBinDir = binDir + "/../bin";
    m_sTestData = binDir + "/../resources/data/mne-cpp-test-data/";
    m_sAveFile = m_sTestData + "MEG/sample/sample_audvis-ave.fif";
    m_sCovFile = m_sTestData + "MEG/sample/sample_audvis-cov.fif";
    const std::string fwdFile = m_sTestData + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    for (const std::string& file : {m_sAveFile, m_sCovFile, fwdFile}) {
        if (!std::filesystem::exists(mne::path_from_utf8(file)))
            MNE_SKIP(("Test data not available: " + file));
    }
    for (const char* tool : {"mne_inverse_operator", "mne_compute_mne", "mne_inverse_pipeline"}) {
        if (!std::filesystem::exists(mne::path_from_utf8(toolPath(tool))))
            MNE_SKIP((std::string("Tool not built: ") + tool));
    }
    MNE_VERIFY(m_scratch.is_valid());
    m_oracle = readJson(fixture("inverse_oracle.json"));
    MNE_VERIFY(m_oracle["operators"].is_object());

    // The forward solution under a name ending in -fwd.fif, so the operator gets the default name <base>-inv.fif.
    // --proj is ignored because the noise covariance has projectors of its own.
    m_sFwdFile = scratch("sample_audvis-meg-eeg-oct-6-fwd.fif");
    MNE_VERIFY(mne::test::copy_file(fwdFile, m_sFwdFile)); // QFile::link writes a .lnk shortcut on Windows, which no reader opens
    const Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", m_sCovFile, "--proj", fixture("pca-proj.fif")});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(result.output.contains("ignoring --proj files"));
    m_sInvFile = scratch("sample_audvis-meg-eeg-oct-6-inv.fif");
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(m_sInvFile)), result.output);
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
    const std::string badFile = scratch("bad.txt");
    {
        std::ofstream bad(badFile);
        bad << "# bad channels\n\nEEG 001\n";
    }

    // MEG only, fixed orientation, no depth weighting; a missing --proj file is reported and skipped
    Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", m_sCovFile, "--meg", "--fixed", "--nodepth", "--proj", scratch("missing-proj.fif"), "--inv", scratch("meg-fixed-inv.fif")});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(result.output.contains("Could not open projection file"));
    compareOperator(scratch("meg-fixed-inv.fif"), "meg_fixed_nodepth");

    // EEG only, diagonal noise covariance, --reg, a bad channel from a file (a missing file is skipped)
    result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", m_sCovFile, "--eeg", "--diagnoise", "--reg", "0.05", "--depth", "--bad", badFile, "--bad", scratch("missing.bad"), "--inv", scratch("eeg-diag-inv.fif")});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(result.output.contains("Could not open bad channel file"));
    compareOperator(scratch("eeg-diag-inv.fif"), "eeg_diag_reg");

    // A diagonal covariance file without projectors: the projectors come from --proj, the average reference is added
    result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", fixture("diag-noproj-cov.fif"), "--proj", fixture("pca-proj.fif"), "--diagnoise", "--inv", scratch("proj-diag-inv.fif")});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(result.output.contains("Adding average EEG reference projector"));
    compareOperator(scratch("proj-diag-inv.fif"), "proj_file_diag");
}

//=============================================================================================================

void TestToolInverseOperator::testInverseOperatorRejectsBadInput()
{
    MNE_COMPARE(run("mne_inverse_operator", {"--noisecov", m_sCovFile}).exitCode, 1);
    MNE_COMPARE(run("mne_inverse_operator", {"--fwd", m_sFwdFile}).exitCode, 1);
    MNE_COMPARE(run("mne_inverse_operator", {"--fwd", scratch("missing-fwd.fif"), "--noisecov", m_sCovFile}).exitCode, 1);
    const Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", scratch("missing-cov.fif"), "--meg"});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.output.contains("Could not read noise covariance"));

    // An otherwise valid operator must not be reported as saved when its destination cannot be opened.
    const std::string out = scratch("missing/test-inv.fif");
    const Result write = run("mne_inverse_operator", {"--fwd", fixture("../../test_tool_forward_surface/data/fwd_a-fwd.fif"), "--noisecov", m_sCovFile, "--meg", "--nodepth", "--inv", out});
    MNE_VERIFY2(write.exitCode == 1, write.output);
    MNE_VERIFY2(write.output.contains("test-inv.fif") && mne::to_lower(write.output).contains("cannot write"), write.output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));
}

//=============================================================================================================

void TestToolInverseOperator::testInverseOperatorMatchesMneC()
{
    // The sample data set ships inverse operators made by MNE-C's mne_inverse_operator with loose 0.2, depth 0.8 and
    // an unregularised noise covariance; MNE-Python's make_inverse_operator reproduces them to the same tolerance.
    const std::string sample = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/MNE-sample-data/MEG/sample/";
    if (!std::filesystem::exists(mne::path_from_utf8(sample + "sample_audvis-meg-oct-6-meg-inv.fif")))
        MNE_SKIP("The MNE sample data set is not available");

    auto evokedRead = read_evoked((sample + "sample_audvis-ave.fif"), 0);
    MNE_VERIFY(evokedRead.has_value());
    const Evoked& evoked = *evokedRead;

    const std::vector<std::array<std::string, 3>> cases = {
        {"sample_audvis-meg-oct-6-meg-inv.fif", "sample_audvis-meg-oct-6-fwd.fif", "--meg"},
        {"sample_audvis-meg-oct-6-meg-fixed-inv.fif", "sample_audvis-meg-oct-6-fwd.fif", "--meg --fixed"},
    };
    for (const auto& [mneC, fwd, options] : cases) {
        const std::string out = scratch("mnec-" + mneC);
        const Result result = run("mne_inverse_operator", mne::StringList{"--fwd", sample + fwd, "--noisecov", sample + "sample_audvis-cov.fif", "--reg", "0", "--inv", out} + mne::split(options, ' '));
        MNE_VERIFY2(result.exitCode == 0, result.output);

        auto ours = InverseOperator::read(out);
        auto theirs = InverseOperator::read((sample + mneC));
        MNE_VERIFY(ours.has_value() && theirs.has_value());
        MNE_COMPARE(ours->nsource, theirs->nsource);
        MNE_COMPARE(ours->nchan, theirs->nchan);

        for (const char* method : {"MNE", "dSPM", "sLORETA"}) {
            MinimumNorm oursMn(*ours, 1.0f / 9.0f, method);
            MinimumNorm theirsMn(*theirs, 1.0f / 9.0f, method);
            const SourceEstimate a = oursMn.calculateInverse(evoked);
            const SourceEstimate b = theirsMn.calculateInverse(evoked);
            MNE_COMPARE(a.data.rows(), b.data.rows());
            const double error = (a.data - b.data).cwiseAbs().maxCoeff() / b.data.cwiseAbs().maxCoeff();
            MNE_VERIFY2(error < kMneCTolerance, std::format("{} {}: {}", mneC, method, error));
        }
    }
}

//=============================================================================================================
// mne_compute_mne
//=============================================================================================================

void TestToolInverseOperator::testComputeMneMatchesPython_data()
{
    mne::test::add_column<std::string>("oracleCase");
    mne::test::add_column<mne::StringList>("args");

    const std::string window = "--tmin 80 --tmax 120 --SIcurrents";
    mne::test::new_row("MNE") << "mne" << mne::split((window + " --meas " + m_sAveFile), ' ');
    mne::test::new_row("sLORETA") << "sloreta" << mne::split((window + " --sLORETA --meas " + m_sAveFile), ' ');
    mne::test::new_row("dSPM baseline") << "dspm_baseline" << mne::split((window + " --spm --bmin -200 --bmax 0 --meas " + m_sAveFile), ' ');
    mne::test::new_row("dSPM baselines file") << "dspm_baseline" << mne::split((window + " --spm --nomatch --meas " + m_sAveFile + " --baselines " + fixture("baselines.txt")), ' ');
    mne::test::new_row("forward as data") << "fwd_mne" << mne::split(std::string("--SIcurrents --tmin 100 --tmax 102 --fwdamp 50 --fwd " + m_sTestData + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif"), ' ');
}

void TestToolInverseOperator::testComputeMneMatchesPython()
{
    MNE_FETCH(std::string, oracleCase);
    MNE_FETCH(mne::StringList, args);
    StcPair stc;
    std::string tag = mne::test::current_data_tag();
    std::ranges::replace(tag, ' ', '_');
    MNE_VERIFY(computeMne(tag, args, stc));
    MNE_COMPARE(stc.lh.data.rows() + stc.rh.data.rows(), static_cast<Index>(m_oracle["nsource"].to_int()));
    const double error = stcError(stc, m_oracle["stc"][oracleCase]);
    MNE_VERIFY2(error < kStcTolerance, std::format("relative error {}", error));
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMneTextOutputs()
{
    // dSPM with label, snapshot, dipole and prediction outputs at the oracle's 13th window sample (101.6 ms)
    const JSONValue& dspm = m_oracle["stc"]["dspm"];
    const double pickMs = dspm["times"].to_array()[3].to_double() * 1000.0;
    const Index pickCol = static_cast<Index>(dspm["cols"].to_array()[3].to_int());
    const std::string v1 = m_sTestData + "subjects/sample/label/lh.V1.label";
    // The vertices of lh.V1 read as a right-hemisphere label (its name starts with rh.)
    const std::string rhLabel = scratch("rh.V1mirror.label");
    MNE_VERIFY(mne::test::copy_file(v1, rhLabel));
    StcPair stc;
    MNE_VERIFY(computeMne("dspm", {"--meas", m_sAveFile, "--spm", "--SIcurrents", "--tmin", "80", "--tmax", "120", "--label", v1, "--label", rhLabel, "--label", scratch("missing.label"), "--labeltag", "v1", "--labelcoords", "--pick", mne::format_number(pickMs, 'f', 3), "--dip", scratch("dspm.dip"), "--diptime", mne::format_number(pickMs, 'f', 3), "--pred", scratch("dspm-pred.txt")}, stc));
    double error = stcError(stc, dspm);
    MNE_VERIFY2(error < kStcTolerance, std::format("relative error {}", error));

    // Label files: "# Time(ms):" header, then vertex x y z (mm) and the estimate per time point
    for (const auto& [file, hemi] : {std::pair{scratch("dspm-v1-lh.label"), 0}, std::pair{scratch("dspm-v1-rh.label"), 1}}) {
        const std::vector<mne::StringList> lines = dataLines(file, true);
        MNE_VERIFY2(lines.size() > 10, file);
        MNE_VERIFY(lines.front().front().starts_with("# Time(ms):"));
        MNE_COMPARE(lines.front().size() - 1, static_cast<std::size_t>(stc.lh.data.cols()));
        for (std::size_t i = 1; i < lines.size(); ++i) {
            const mne::StringList& line = lines[i];
            MNE_COMPARE(line.size(), 4 + static_cast<std::size_t>(stc.lh.data.cols()));
            for (Index t = 0; t < stc.lh.data.cols(); ++t) {
                const double expected = stc.value(hemi, mne::to_int(line[0]).value_or(0), t);
                MNE_VERIFY(std::abs(mne::to_double(line[4 + t]).value_or(0.0) - expected) <= 1e-6 * std::abs(expected) + 1e-12);
            }
        }
    }

    // --pick: vertex and estimate per hemisphere at the nearest time point
    error = 0.0;
    for (const auto& [hemi, name] : {std::pair{0, "lh"}, std::pair{1, "rh"}}) {
        const std::vector<mne::StringList> lines = dataLines(scratch(std::format("dspm-pick{}-{}.w", std::lround(pickMs), name)));
        MNE_COMPARE(static_cast<Index>(lines.size()), hemi == 0 ? stc.lh.data.rows() : stc.rh.data.rows());
        for (const mne::StringList& line : lines)
            error = std::max(error, std::abs(mne::to_double(line[1]).value_or(0.0) - stc.value(hemi, mne::to_int(line[0]).value_or(0), pickCol)));
    }
    MNE_VERIFY(error <= 1e-6 * stc.lh.data.cwiseAbs().maxCoeff());

    // --dip: position and normal of each source as MNE-Python reads them from the operator, and the estimate
    const std::vector<mne::StringList> dip = dataLines(scratch("dspm.dip"));
    MNE_COMPARE(static_cast<int>(dip.size()), m_oracle["nsource"].to_int());
    const JSONArray& vertices = dspm["vertices"].to_array();
    const JSONArray& hemis = dspm["hemis"].to_array();
    const JSONArray& rr = m_oracle["sources"]["rr"].to_array();
    const JSONArray& nn = m_oracle["sources"]["nn"].to_array();
    const int nLh = m_oracle["nsource_lh"].to_int();
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const int hemi = hemis[i].to_int();
        const Index row = stc.row(hemi, vertices[i].to_int()) + (hemi == 0 ? 0 : nLh);
        const mne::StringList& line = dip[static_cast<std::size_t>(row)];
        MNE_COMPARE(mne::to_int(line[0]).value_or(0), vertices[i].to_int());
        const std::vector<double> pos = doubles(rr[i]);
        const std::vector<double> normal = doubles(nn[i]);
        for (int k = 0; k < 3; ++k) {
            MNE_VERIFY(std::abs(mne::to_double(line[1 + k]).value_or(0.0) - pos[static_cast<std::size_t>(k)]) < 1e-6);
            MNE_VERIFY(std::abs(mne::to_double(line[4 + k]).value_or(0.0) - normal[static_cast<std::size_t>(k)]) < 1e-5);
        }
        MNE_VERIFY(std::abs(mne::to_double(line[7]).value_or(0.0) - stc.value(hemi, vertices[i].to_int(), pickCol)) <= 1e-6 * std::abs(mne::to_double(line[7]).value_or(0.0)) + 1e-12);
    }

    // --pred: the data the regularised model predicts, one row per inverse-operator channel
    auto inv = InverseOperator::read(m_sInvFile);
    MNE_VERIFY(inv.has_value());
    const std::vector<mne::StringList> pred = dataLines(scratch("dspm-pred.txt"));
    MNE_COMPARE(static_cast<int>(pred.size()), inv->nchan);
    const JSONValue& predicted = m_oracle["predicted"];
    const JSONArray& channels = predicted["channels"].to_array();
    const JSONArray& values = predicted["values"].to_array();
    const std::vector<double> cols = doubles(predicted["cols"]);
    double maxError = 0.0;
    double maxValue = 0.0;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const int channel = channel_index(inv->noise_cov.names, channels[i].to_string());
        MNE_VERIFY(channel >= 0);
        const std::vector<double> expected = doubles(values[i]);
        const mne::StringList& row = pred[static_cast<std::size_t>(channel)];
        for (std::size_t j = 0; j < cols.size(); ++j) {
            maxError = std::max(maxError, std::abs(mne::to_double(row[static_cast<std::size_t>(cols[j])]).value_or(0.0) - expected[j]));
            maxValue = std::max(maxValue, std::abs(expected[j]));
        }
    }
    MNE_VERIFY2(maxError < kStcTolerance * maxValue, std::format("prediction error {} of {}", maxError, maxValue));
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMnePostProcessing()
{
    // The signed normal component of dSPM is the reference; it matches MNE-Python
    const mne::StringList base = {"--meas", m_sAveFile, "--tmin", "80", "--tmax", "120", "--method", "dSPM", "--picknormalcomp"};
    StcPair reference;
    const std::string label = m_sTestData + "subjects/sample/label/lh.V1.label";
    MNE_VERIFY(computeMne("normal", base + mne::StringList{"--SIcurrents", "--label", label, "--labeltag", "tbt", "--labeltimebytime", "--labelcoords"}, reference));
    const double error = stcError(reference, m_oracle["stc"]["dspm_normal"]);
    MNE_VERIFY2(error < kStcTolerance, std::format("relative error {}", error));
    const Index nTimes = reference.lh.data.cols();

    // Time-by-time columns follow label order, skipping vertices outside the source space.
    // Compare the coordinates directly with FreeSurfer's millimetres, not the in-memory metres.
    const auto rows = dataLines(scratch("normal-tbt-lh.label"), true);
    MNE_COMPARE(std::ssize(rows), nTimes + 4);
    std::ifstream input(mne::path_from_utf8(label));
    std::string comment;
    std::getline(input, comment);
    int count = 0;
    MNE_VERIFY(input >> count);
    std::size_t column = 1;
    for (int i = 0; i < count; ++i) {
        int vertex = 0;
        std::array<double, 3> mm{};
        double weight = 0.0;
        MNE_VERIFY(input >> vertex >> mm[0] >> mm[1] >> mm[2] >> weight);
        const auto source = reference.row(0, vertex);
        if (source < 0)
            continue;
        for (const auto& row : rows)
            MNE_VERIFY(column < row.size());
        MNE_VERIFY(mne::to_int(rows[0][column]) == vertex);
        for (std::size_t axis = 0; axis < mm.size(); ++axis)
            MNE_VERIFY(std::abs(mne::to_double(rows[axis + 1][column]).value_or(NAN) - mm[axis]) < 1e-4);
        for (Index t = 0; t < nTimes; ++t) {
            const double expected = reference.lh.data(source, t);
            MNE_VERIFY(std::abs(mne::to_double(rows[4 + t][column]).value_or(NAN) - expected) <= 1e-6 * std::abs(expected) + 1e-12);
        }
        ++column;
    }
    MNE_VERIFY(column > 1);
    for (const auto& row : rows)
        MNE_COMPARE(row.size(), column);
    for (Index t = 0; t < nTimes; ++t)
        MNE_VERIFY(std::abs(mne::to_double(rows[4 + t][0]).value_or(NAN) - 1000.0 * (reference.lh.tmin + static_cast<double>(t) * reference.lh.tstep)) < 1e-3);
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
        mne::StringList args;
        int mode;
    };
    const std::vector<Variant> variants = {{"absmax", {"--abs", "--collapse"}, 1}, {"l1", {"--collapse1", "--scaleby", "2"}, 2}, {"l2", {"--collapse2", "--scaleto", "20"}, 3}};
    for (const Variant& variant : variants) {
        StcPair stc;
        MNE_VERIFY(computeMne(variant.name, base + variant.args, stc));
        MNE_COMPARE(stc.lh.data.cols(), nTimes);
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
        MNE_VERIFY2(worst < 1e-5 * factor * referenceMax, std::format("{}: {}", variant.name, worst));
    }
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMneDefaultNames()
{
    // Without --out the estimate is named after the data: <base>-dspm[-set<n>]-<hemi>.stc and <fwd base>-fwd-mne
    const std::string ave = scratch("evk-ave.fif");
    MNE_VERIFY(mne::test::copy_file(m_sAveFile, ave)); // QFile::link writes a .lnk shortcut on Windows, which no reader opens
    Result result = run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", ave, "--set", "1", "--spm", "--nave", "10", "--SIcurrents", "--tmin", "80", "--tmax", "120"});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    StcPair stc;
    MNE_VERIFY(readStcPair(scratch("evk-dspm"), stc));
    const double error = stcError(stc, m_oracle["stc"]["dspm_nave10"]);
    MNE_VERIFY2(error < kStcTolerance, std::format("relative error {}", error));

    result = run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", ave, "--set", "2", "--tmin", "80", "--tmax", "90"});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(scratch("evk-mne-set2-lh.stc"))) && std::filesystem::exists(mne::path_from_utf8(scratch("evk-mne-set2-rh.stc"))));

    result = run("mne_compute_mne", {"--inv", m_sInvFile, "--fwd", m_sFwdFile, "--sLORETA", "--tmin", "0", "--tmax", "1"});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(scratch("sample_audvis-meg-eeg-oct-6-fwd-mne-lh.stc"))));
}

//=============================================================================================================

void TestToolInverseOperator::testComputeMneRejectsBadInput()
{
    MNE_COMPARE(run("mne_compute_mne", {"--meas", m_sAveFile}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_mne", {"--inv", m_sInvFile}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--method", "LCMV"}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_mne", {"--inv", scratch("missing-inv.fif"), "--meas", m_sAveFile}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", scratch("missing-ave.fif")}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--fwd", scratch("missing-fwd.fif")}).exitCode, 1);
    // A file without evoked data
    MNE_COMPARE(run("mne_compute_mne", {"--inv", m_sInvFile, "--meas", fixture("pca-proj.fif")}).exitCode, 1);
}

//=============================================================================================================

void TestToolInverseOperator::testCmneModeRequirements()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath("mne_compute_cmne"))))
        MNE_SKIP("mne_compute_cmne not built");

    // Reject incomplete requests before loading data, starting Python or creating a replacement model.
    const mne::StringList inputs{"--fwd", m_sFwdFile, "--cov", m_sCovFile};
    const auto compute = run("mne_compute_cmne", inputs + mne::StringList{"--evoked", m_sAveFile});
    MNE_VERIFY2(compute.exitCode == 1 && compute.output.contains("--out"), compute.output);

    const auto training = inputs + mne::StringList{"--epochs", scratch("epochs.fif"), "--python", scratch("unused-python")};
    const auto train = run("mne_compute_cmne", training + mne::StringList{"--mode", "train", "--onnx-out", ""});
    MNE_VERIFY2(train.exitCode == 1 && train.output.contains("--onnx-out"), train.output);

    const std::string model = scratch("updated.onnx");
    const auto finetune = training + mne::StringList{"--mode", "finetune", "--onnx-out", model};
    const auto unspecified = run("mne_compute_cmne", finetune);
    MNE_VERIFY2(unspecified.exitCode == 1 && unspecified.output.contains("--finetune"), unspecified.output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(model)));
    const auto missing = run("mne_compute_cmne", finetune + mne::StringList{"--finetune", scratch("missing.onnx")});
    MNE_VERIFY2(missing.exitCode == 1 && missing.output.contains("missing.onnx"), missing.output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(model)));
}

//=============================================================================================================

void TestToolInverseOperator::testLabelSspRejectsInvalidSelection()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath("mne_label_ssp"))))
        MNE_SKIP("mne_label_ssp not built");

    // The eight-source fixture has vertices 0..7. The label coordinates are in millimetres.
    const std::string valid = scratch("point.label");
    const std::string empty = scratch("empty.label");
    const std::string absent = scratch("absent.label");
    MNE_VERIFY(mne::test::write_file(valid, "#!ascii label\n1\n1 20 10 60 0\n"));
    MNE_VERIFY(mne::test::write_file(empty, "#!ascii label\n0\n"));
    MNE_VERIFY(mne::test::write_file(absent, "#!ascii label\n1\n8 0 0 0 0\n"));
    const std::string out = scratch("rejected-proj.fif");
    const mne::StringList base{"--fwd", fixture("../../test_tool_forward_surface/data/fwd_a-fwd.fif"), "--out", out};
    const auto reject = [&](const mne::StringList& args, std::string_view diagnostic) {
        const auto result = run("mne_label_ssp", base + args);
        MNE_VERIFY2(result.exitCode == 1 && result.output.contains(diagnostic), result.output);
        MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));
    };
    reject({}, "--label");
    reject({"--label", valid, "--ncomp", "0"}, "--ncomp");
    reject({"--label", empty}, "no vertices");
    reject({"--label", absent}, "No projectors");
    // Do not save a partial set if a subsequent label cannot be read.
    reject({"--label", valid, "--label", scratch("missing.label")}, "missing.label");
}

//=============================================================================================================

void TestToolInverseOperator::testSensitivityMapRejectsBadOutputOrMethod()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath("mne_sensitivity_map"))))
        MNE_SKIP("mne_sensitivity_map not built");

    const std::string fwd = fixture("../../test_tool_forward_surface/data/fwd_a-fwd.fif");
    const auto missing = run("mne_sensitivity_map", {"--fwd", fwd});
    MNE_VERIFY2(missing.exitCode == 1 && missing.output.contains("--out"), missing.output);
    const std::string out = scratch("sensitivity.txt");
    const auto unknown = run("mne_sensitivity_map", {"--fwd", fwd, "--method", "unsupported", "--out", out});
    MNE_VERIFY2(unknown.exitCode == 1 && unknown.output.contains("unsupported"), unknown.output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));
    const auto blocked = run("mne_sensitivity_map", {"--fwd", fwd, "--method", "svd", "--out", scratch("missing/map.txt")});
    MNE_VERIFY2(blocked.exitCode == 1 && blocked.output.contains("map.txt"), blocked.output);
    MNE_VERIFY(!std::filesystem::exists(m_scratch.file_path("missing/map.txt")));
}

//=============================================================================================================
// mne_inverse_pipeline
//=============================================================================================================

void TestToolInverseOperator::testPipelineMatchesPython()
{
    // Two mne_compute_mne nodes, the second after the first, each checked by its exit code
    const std::string window = " --SIcurrents --tmin 80 --tmax 120 --meas " + m_sAveFile;
    const std::string project = writeProject("two_estimates", {{"normal", "--inv {{inv}} --spm --picknormalcomp --out " + scratch("pipe-normal") + window, ""}, {"sloreta", "--inv {{inv}} --sLORETA --out " + scratch("pipe-sloreta") + window, "normal"}});

    Result result = run("mne_inverse_pipeline", {"--project", project, "--dry-run"});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(result.output.contains("Dry run complete. 2 nodes validated."));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(scratch("pipe-normal-lh.stc"))));

    result = run("mne_inverse_pipeline", {"--project", project});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(result.output.contains("normal -> sloreta"));
    for (const auto& [prefix, oracleCase] : {std::pair{"pipe-normal", "dspm_normal"}, std::pair{"pipe-sloreta", "sloreta"}}) {
        StcPair stc;
        MNE_VERIFY(readStcPair(scratch(prefix), stc));
        const double error = stcError(stc, m_oracle["stc"][oracleCase]);
        MNE_VERIFY2(error < kStcTolerance, std::format("{}: relative error {}", prefix, error));
    }

    // A failing check stops the pipeline before the second node
    const std::string failing = writeProject("failing", {{"broken", "--inv {{inv}} --method LCMV --meas " + m_sAveFile, ""}, {"after", "--inv {{inv}} --out " + scratch("never") + window, "broken"}});
    result = run("mne_inverse_pipeline", {"--project", failing});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.output.contains("Pipeline stopped at node 'broken'"));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(scratch("never-lh.stc"))));

    result = run("mne_inverse_pipeline", {"--list-ops"});
    MNE_COMPARE(result.exitCode, 0);
    MNE_VERIFY(result.output.contains("ipc_command"));
    MNE_VERIFY(result.output.contains("make_inverse_operator"));
}

//=============================================================================================================

void TestToolInverseOperator::testPipelineRejectsInvalidProjects()
{
    MNE_COMPARE(run("mne_inverse_pipeline", {}).exitCode, 1);
    MNE_COMPARE(run("mne_inverse_pipeline", {"--project", scratch("missing.mna")}).exitCode, 1);

    const auto write = [this](const std::string& name, const std::string& json) {
        const std::string path = scratch(name);
        std::ofstream(path) << json;
        return path;
    };
    const std::string empty = write("empty.mna", R"({"mna_version":"1.0","name":"empty","pipeline":[]})");
    Result result = run("mne_inverse_pipeline", {"--project", empty});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.output.contains("pipeline is empty"));

    // An unregistered op and an input from a node that does not exist
    const std::string invalid = write("invalid.mna", R"({"mna_version":"1.0","name":"invalid","pipeline":[{"id":"a","op_type":"no_such_op","inputs":[{"name":"x","data_kind":"custom","direction":"input","source_node":"ghost","source_port":"y"}],"outputs":[]}]})");
    result = run("mne_inverse_pipeline", {"--project", invalid});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.output.contains("unregistered op type 'no_such_op'"));
    MNE_VERIFY(result.output.contains("unknown source node 'ghost'"));

    // A built-in op this tool has no implementation of: it must not report success without running
    const std::string internal = write("internal.mna", R"({"mna_version":"1.0","name":"internal","pipeline":[{"id":"load","op_type":"load_fiff_evoked","attributes":{"evoked_path":"x-ave.fif"},"inputs":[],"outputs":[{"name":"evoked","data_kind":"evoked","direction":"output"}]}]})");
    for (const mne::StringList& extra : {mne::StringList{}, mne::StringList{"--dry-run"}}) {
        result = run("mne_inverse_pipeline", mne::StringList{"--project", internal} + extra);
        MNE_COMPARE(result.exitCode, 1);
        MNE_VERIFY(result.output.contains("has no implementation in mne_inverse_pipeline"));
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolInverseOperator, MNE_TEST(testInverseOperatorMatchesPython), MNE_TEST(testInverseOperatorVariantsMatchPython), MNE_TEST(testInverseOperatorRejectsBadInput), MNE_TEST(testInverseOperatorMatchesMneC), MNE_TEST_DATA(testComputeMneMatchesPython), MNE_TEST(testComputeMneTextOutputs), MNE_TEST(testComputeMnePostProcessing), MNE_TEST(testComputeMneDefaultNames), MNE_TEST(testComputeMneRejectsBadInput), MNE_TEST(testCmneModeRequirements), MNE_TEST(testLabelSspRejectsInvalidSelection), MNE_TEST(testSensitivityMapRejectsBadOutputOrMethod), MNE_TEST(testPipelineMatchesPython), MNE_TEST(testPipelineRejectsInvalidProjects))
