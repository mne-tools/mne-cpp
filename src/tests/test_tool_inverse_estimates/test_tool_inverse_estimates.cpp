//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_inverse_estimates.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November, 2026
 * @brief    Tests raw inverse estimates, mapping, smoothing and STC file operations against MNE-Python and closed forms.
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

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/json.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/source_estimate.h>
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
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <format>
#include <filesystem>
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

/** The arguments of @p a followed by those of @p b, as QStringList::operator+(). */
mne::StringList operator+(mne::StringList a, const mne::StringList& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

/** A file of this test's data directory. */
std::string fixture(const char* name)
{
    return std::string(DATA_DIR) + "/" + std::string(name);
}

// The tools write float32 STC files and six-digit text; MNE-Python and MNE-CPP agree to about 1e-7 of the largest value
constexpr double kTolerance = 1e-5;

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

/** The row of a source vertex in a source estimate, -1 if the estimate does not have it. */
Index rowOf(const SourceEstimate& stc, int vertex)
{
    const auto found = std::ranges::find(stc.vertices, VertexIndex(vertex));
    return found == stc.vertices.end() ? -1 : found - stc.vertices.begin();
}

SourceEstimate readStc(const std::string& path)
{
    auto read = SourceEstimate::read(path);
    return read ? std::move(*read) : SourceEstimate();
}

/**
 * The largest difference to the oracle case's sources of the given hemispheres that the estimates have, relative
 * to the largest oracle value, and the number of sources compared.
 */
std::pair<double, int> stcError(const SourceEstimate& lh, const SourceEstimate& rh, const JSONValue& oracleCase)
{
    const JSONArray& vertices = oracleCase["vertices"].to_array();
    const JSONArray& hemis = oracleCase["hemis"].to_array();
    const JSONArray& expected = oracleCase["values"].to_array();
    const std::vector<double> cols = doubles(oracleCase["cols"]);
    double maxError = 0.0;
    double maxValue = 0.0;
    int compared = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const SourceEstimate& stc = hemis[i].to_int() == 0 ? lh : rh;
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
std::vector<std::vector<double>> numberLines(const std::string& path)
{
    std::vector<std::vector<double>> lines;
    std::ifstream file(mne::path_from_utf8(path));
    if (!file.is_open())
        return lines;
    std::string raw;
    while (std::getline(file, raw)) {
        const std::string line(mne::trimmed(raw));
        if (line.empty() || line.starts_with('#'))
            continue;
        std::vector<double> values;
        for (const std::string_view word : mne::split_whitespace(line))
            values.push_back(mne::to_double(word).value_or(0.0));
        lines.push_back(std::move(values));
    }
    return lines;
}

/** Width and height from the IHDR chunk of a PNG file, {0, 0} if it is not a PNG file. */
std::pair<int, int> pngSize(const std::string& path)
{
    std::ifstream file(mne::path_from_utf8(path), std::ios::binary);
    if (!file.is_open())
        return {0, 0};
    std::string head(24, '\0');
    head.resize(static_cast<std::size_t>(file.read(head.data(), 24).gcount()));
    if (head.size() < 24 || !head.starts_with("\x89PNG\r\n\x1a\n") || head.substr(12, 4) != "IHDR")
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

class TestToolInverseEstimates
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
    std::string m_sFwdFile;
    std::string m_sInvFile;
    std::string m_sV1Label;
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
        // The tools run without SUBJECTS_DIR (the child inherits this environment)
        mne::test::unset_environment("SUBJECTS_DIR");
        mne::ProcessOptions options;
        options.working_dir = m_scratch.path(); // Relative STC paths in averaging descriptions, even if the parent path has spaces.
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

    bool writeEstimate(const std::string& name, std::string_view samples) const
    {
        if (!mne::test::write_file(scratch(name + ".csv"), samples))
            return false;
        const auto estimate = SourceEstimate::read_csv(m_scratch.file_path(name + ".csv"));
        return !estimate.empty() && estimate.write(m_scratch.file_path(name + ".stc"));
    }

    /** Compares a label time course file ("time value" lines) with an oracle label mean. */
    void compareLabelMeans(const std::string& file, const char* key)
    {
        const std::vector<std::vector<double>> lines = numberLines(file);
        const std::vector<double> times = doubles(m_oracle["label_means"]["times"]);
        const std::vector<double> expected = doubles(m_oracle["label_means"][key]);
        MNE_COMPARE(lines.size(), expected.size());
        const double scale = std::abs(*std::ranges::max_element(expected, {}, [](double v) { return std::abs(v); }));
        for (std::size_t t = 0; t < lines.size(); ++t) {
            MNE_VERIFY(std::abs(lines[t][0] - times[t]) < 1e-5);
            MNE_VERIFY2(std::abs(lines[t][1] - expected[t]) <= kTolerance * scale, std::format("{} at {}: {} vs {}", key, t, lines[t][1], expected[t]));
        }
    }

public:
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

    void testAverageEstimates();
    void testProcessStcScaling();
    void testUniformStcEmptySelection();
    void testVolumeOverlay();

    void testSmoothMatchesOracle();
    void testSmoothRejectsBadInput();
};

//=============================================================================================================

void TestToolInverseEstimates::initTestCase()
{
    const std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sBinDir = binDir + "/../bin";
    m_sTestData = binDir + "/../resources/data/mne-cpp-test-data/";
    m_sAveFile = m_sTestData + "MEG/sample/sample_audvis-ave.fif";
    m_sFwdFile = m_sTestData + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    m_sV1Label = m_sTestData + "subjects/sample/label/lh.V1.label";
    const std::string covFile = m_sTestData + "MEG/sample/sample_audvis-cov.fif";
    for (const std::string& file : {m_sAveFile, m_sFwdFile, covFile, m_sV1Label}) {
        if (!std::filesystem::exists(mne::path_from_utf8(file)))
            MNE_SKIP(("Test data not available: " + file));
    }
    for (const char* tool : {"mne_inverse_operator", "mne_compute_raw_inverse", "mne_make_movie", "mne_map_data", "mne_smooth"}) {
        if (!std::filesystem::exists(mne::path_from_utf8(toolPath(tool))))
            MNE_SKIP((std::string("Tool not built: ") + tool));
    }
    MNE_VERIFY(m_scratch.is_valid());
    m_oracle = readJson(fixture("estimates_oracle.json"));
    MNE_VERIFY(m_oracle["stc"].is_object());

    m_sInvFile = scratch("sample-inv.fif");
    const Result result = run("mne_inverse_operator", {"--fwd", m_sFwdFile, "--noisecov", covFile, "--inv", m_sInvFile});
    MNE_VERIFY2(result.exitCode == 0, result.output);
}

//=============================================================================================================
// mne_compute_raw_inverse
//=============================================================================================================

void TestToolInverseEstimates::testRawInverseRawDataMatchesPython()
{
    // MNE, normal component, nave 1 (apply_inverse_raw pick_ori="normal") and dSPM with --nave 4
    // Without --out, the pair belongs next to the raw input. Keep that input in scratch.
    const std::string raw = scratch("short_raw.fif");
    MNE_VERIFY(mne::test::copy_file(fixture("sample_audvis_crop_raw.fif"), raw));
    for (const auto& [name, out, args] : {std::tuple{"raw_mne_normal", scratch("normal"), mne::StringList{"--picknormalcomp", "--out", scratch("normal-lh.stc")}}, std::tuple{"raw_dspm_nave4", scratch("short_raw-spm"), mne::StringList{"--spm", "--nave", "4"}}}) {
        const Result result = run("mne_compute_raw_inverse", mne::StringList{"--in", raw, "--inv", m_sInvFile, "--snr", "3"} + args);
        MNE_VERIFY2(result.exitCode == 0, result.output);
        const SourceEstimate lh = readStc(out + "-lh.stc");
        const SourceEstimate rh = readStc(out + "-rh.stc");
        MNE_VERIFY(!lh.empty() && !rh.empty());
        MNE_COMPARE(lh.data.cols(), 151);
        // The time of the first sample is first_samp / sfreq, as MNE-C writes it
        MNE_VERIFY(std::abs(lh.tmin - m_oracle["raw_tmin"].to_double()) < 1e-4);
        const auto [error, compared] = stcError(lh, rh, m_oracle["stc"][name]);
        MNE_COMPARE(static_cast<std::size_t>(compared), m_oracle["stc"][name]["vertices"].to_array().size());
        MNE_VERIFY2(error < kTolerance, std::format("{}: relative error {}", name, error));
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseEvokedMatchesPython()
{
    // All four sets, named after the data file and each set's comment; set 1 is compared with MNE-Python
    const std::string ave = scratch("evk-ave.fif");
    MNE_VERIFY(mne::test::copy_file(m_sAveFile, ave)); // QFile::link writes a .lnk shortcut on Windows, which no reader opens
    const Result result = run("mne_compute_raw_inverse", {"--in", ave, "--inv", m_sInvFile, "--snr", "3", "--spm", "--bmin", "-200", "--bmax", "0"});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    for (const char* comment : {"left_auditory", "right_auditory", "left_visual", "right_visual"})
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(scratch(std::format("evk-ave-spm-{}-lh.stc", comment)))), comment);
    const SourceEstimate lh = readStc(scratch("evk-ave-spm-left_auditory-lh.stc"));
    const SourceEstimate rh = readStc(scratch("evk-ave-spm-left_auditory-rh.stc"));
    MNE_COMPARE(lh.data.cols(), 421);
    const auto [error, compared] = stcError(lh, rh, m_oracle["stc"]["dspm_baseline_all"]);
    MNE_VERIFY(compared > 100);
    MNE_VERIFY2(error < kTolerance, std::format("relative error {}", error));
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseLabelsMatchPython()
{
    // One label with --out: <out>-<comment>; the dSPM noise normalisation uses the set's number of averages
    Result result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "3", "--spm", "--set", "0", "--bmin", "-200", "--bmax", "0", "--label", m_sV1Label, "--out", scratch("v1")});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    SourceEstimate lh = readStc(scratch("v1-left_auditory"));
    MNE_VERIFY(!lh.empty());
    auto [error, compared] = stcError(lh, SourceEstimate(), m_oracle["stc"]["dspm_baseline_all"]);
    MNE_COMPARE(static_cast<Index>(compared), lh.data.rows());
    MNE_VERIFY2(error < kTolerance, std::format("lh.V1: relative error {}", error));

    // Two labels without --out: <label base>-spm-<hemi>.stc next to each label
    const std::string v1 = scratch("lh.V1.label");
    const std::string tt = scratch("rh.transversetemporal.label");
    MNE_VERIFY(mne::test::copy_file(m_sV1Label, v1) && mne::test::copy_file(fixture("rh.transversetemporal.label"), tt));
    result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "3", "--spm", "--set", "0", "--bmin", "-200", "--bmax", "0", "--label", v1, "--label", tt, "--label", scratch("missing.label")});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    lh = readStc(scratch("lh.V1-spm-lh.stc"));
    const SourceEstimate rh = readStc(scratch("rh.transversetemporal-spm-rh.stc"));
    MNE_VERIFY(!lh.empty() && !rh.empty());
    std::tie(error, compared) = stcError(lh, rh, m_oracle["stc"]["dspm_baseline_all"]);
    MNE_COMPARE(static_cast<Index>(compared), lh.data.rows() + rh.data.rows());
    MNE_VERIFY2(error < kTolerance, std::format("two labels: relative error {}", error));
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseLabelDirMatchesPython()
{
    // The mean normal-component waveform of each label; labels of unknown hemisphere or without sources are skipped
    const std::string dir = scratch("labels");
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(dir)));
    MNE_VERIFY(mne::test::copy_file(m_sV1Label, dir + "/lh.V1.label"));
    MNE_VERIFY(mne::test::copy_file(fixture("rh.transversetemporal.label"), dir + "/rh.transversetemporal.label"));
    MNE_VERIFY(mne::test::copy_file(m_sV1Label, dir + "/bogus.label"));
    {
        std::ofstream outside((dir + "/lh.outside.label"));
        outside << "#!ascii label\n1\n999999 0.0 0.0 0.0 0.0\n";
        std::ofstream notes((dir + "/notes.txt"));
        notes << "not a label\n";
    }
    const Result result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "3", "--spm", "--set", "0", "--bmin", "-200", "--bmax", "0", "--labeldir", dir, "--out", scratch("labeldir"), "--labellist", scratch("labels.txt")});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_VERIFY(result.output.contains("unknown hemisphere"));

    const SourceEstimate stc = readStc(scratch("labeldir-left_auditory-lh.stc"));
    MNE_COMPARE(stc.data.rows(), 2);
    for (const auto& [row, key] : {std::pair{0, "dspm_normal_bl_lh_v1"}, std::pair{1, "dspm_normal_bl_rh_tt"}}) {
        const std::vector<double> expected = doubles(m_oracle["label_means"][key]);
        MNE_COMPARE(stc.data.cols(), static_cast<Index>(expected.size()));
        const double scale = Map<const VectorXd>(expected.data(), static_cast<Index>(expected.size())).cwiseAbs().maxCoeff();
        for (Index t = 0; t < stc.data.cols(); ++t)
            MNE_VERIFY2(std::abs(stc.data(row, t) - expected[static_cast<std::size_t>(t)]) <= kTolerance * scale, key);
    }
    std::optional<std::string> list = mne::test::read_file(scratch("labels.txt"));
    MNE_VERIFY(list.has_value());
    std::erase(*list, '\r'); // read as text
    MNE_COMPARE(*list, std::string("lh.V1.label\nrh.transversetemporal.label\n"));
}

//=============================================================================================================

void TestToolInverseEstimates::testRawInverseRejectsBadInput()
{
    MNE_COMPARE(run("mne_compute_raw_inverse", {"--inv", m_sInvFile}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--labeldir", scratch("labels")}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--snr", "0"}).exitCode, 1);
    MNE_COMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", scratch("missing-inv.fif")}).exitCode, 1);
    const Result result = run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--set", "7", "--out", scratch("none")});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.output.contains("out of range"));
    // An unwritable left hemisphere must fail the pair, not proceed to the right hemisphere.
    const std::string prefix = scratch("rejected");
    MNE_VERIFY(std::filesystem::create_directory(mne::path_from_utf8(prefix + "-lh.stc")));
    const auto failed = run("mne_compute_raw_inverse", {"--in", fixture("sample_audvis_crop_raw.fif"), "--inv", m_sInvFile, "--out", prefix});
    MNE_VERIFY2(failed.exitCode == 1 && failed.output.contains("rejected-lh.stc"), failed.output);
    MNE_VERIFY(std::filesystem::is_directory(mne::path_from_utf8(prefix + "-lh.stc")));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(prefix + "-rh.stc")));

    // A label directory without labels
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(scratch("nolabels"))));
    MNE_COMPARE(run("mne_compute_raw_inverse", {"--in", m_sAveFile, "--inv", m_sInvFile, "--set", "0", "--labeldir", scratch("nolabels"), "--out", scratch("none")}).exitCode, 1);
}

//=============================================================================================================
// mne_make_movie
//=============================================================================================================

void TestToolInverseEstimates::testMakeMovieLabelsMatchPython()
{
    // The dSPM estimate of set 1 averaged over the sources of a label of either hemisphere
    for (const auto& [label, key] : {std::pair{m_sV1Label, "dspm_lh_v1"}, std::pair{fixture("rh.transversetemporal.label"), "dspm_rh_tt"}}) {
        const std::string out = scratch(std::string(key) + ".txt");
        const Result result = run("mne_make_movie", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--set", "0", "--snr", "3", "--method", "dSPM", "--label", label, "--labelout", out});
        MNE_VERIFY2(result.exitCode == 0, result.output);
        compareLabelMeans(out, key);
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testMakeMovieFrames()
{
    // A small estimate on four left and three right sources: frames at 10 and 30 ms of 0..30 ms in steps of 10 ms
    const std::string prefix = scratch("movie");
    MatrixXd lhData(4, 4);
    lhData << 4, -4, 8, -8, 6, -6, 9, -9, 8, -8, 10, -10, 10, -10, 12, -12;
    VectorXi lhVertices(4);
    lhVertices << 0, 1, 2, 3;
    MNE_VERIFY(SourceEstimate(lhData, make_indices<VertexIndex>(lhVertices), 0.0f, 0.01f).write((prefix + "-lh.stc")));
    MatrixXd rhData = MatrixXd::Constant(3, 4, 20.0);
    VectorXi rhVertices(3);
    rhVertices << 0, 1, 2;
    MNE_VERIFY(SourceEstimate(rhData, make_indices<VertexIndex>(rhVertices), 0.0f, 0.01f).write((prefix + "-rh.stc")));

    const std::string subjects = m_sTestData + "subjects";
    Result result = run("mne_make_movie", {"--stcin", prefix, "--subject", "sample", "--subjects-dir", subjects, "--surface", "white", "--signed", "--tmin", "0.01", "--tmax", "0.03", "--tstep", "0.02", "--width", "48", "--height", "36", "--png", prefix});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    // Frames are numbered across the hemispheres
    for (const char* frame : {"lh-00000", "lh-00001", "rh-00002", "rh-00003"})
        MNE_COMPARE(pngSize(prefix + "-" + frame + ".png"), std::pair(48, 36));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(prefix + "-lh-00002.png")));

    // Every view renders one frame of the left hemisphere
    for (const char* view : {"med", "dor", "ven", "ros", "cau"}) {
        const std::string out = scratch(std::string("view-") + view);
        result = run("mne_make_movie", {"--stcin", prefix, "--subject", "sample", "--subjects-dir", subjects, "--surface", "white", "--lh", "--view", view, "--tmin", "0", "--tmax", "0", "--width", "32", "--height", "24", "--png", out});
        MNE_VERIFY2(result.exitCode == 0, result.output);
        MNE_COMPARE(pngSize(out + "-lh-00000.png"), std::pair(32, 24));
    }

    // From the inverse operator and the data: both hemispheres of the estimate are rendered (the subject defaults to sample)
    const std::string computed = scratch("computed");
    result = run("mne_make_movie", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--set", "0", "--method", "MNE", "--subjects-dir", subjects, "--surface", "white", "--tmin", "0.1", "--tmax", "0.1", "--width", "32", "--height", "24", "--png", computed});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    MNE_COMPARE(pngSize(computed + "-lh-00000.png"), std::pair(32, 24));
    MNE_COMPARE(pngSize(computed + "-rh-00001.png"), std::pair(32, 24));

    // Without --png nothing is rendered; an estimate of the left hemisphere only is enough. The label time course
    // is the mean over the label's sources (vertices 1 and 3 and one without a source) at 0, 20 ms
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(prefix + "-rh.stc")));
    const std::string label = scratch("lh.small.label");
    {
        std::ofstream labelFile(label);
        labelFile << "#!ascii label\n3\n1 0.0 0.0 0.0 0.0\n3 0.0 0.0 0.0 0.0\n50000 0.0 0.0 0.0 0.0\n";
    }
    result = run("mne_make_movie", {"--stcin", prefix, "--label", label, "--labelout", scratch("small-movie.txt"), "--tstep", "0.02"});
    MNE_COMPARE(result.exitCode, 0);
    MNE_VERIFY(result.output.contains("No --png specified"));
    const std::vector<std::vector<double>> lines = numberLines(scratch("small-movie.txt"));
    MNE_COMPARE(lines.size(), std::size_t(2));
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const Index t = static_cast<Index>(2 * i);
        MNE_VERIFY(std::abs(lines[i][0] - 0.01 * static_cast<double>(t)) < 1e-6);
        MNE_VERIFY(std::abs(lines[i][1] - (lhData(1, t) + lhData(3, t)) / 2.0) < 1e-5);
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testMakeMovieRejectsBadInput()
{
    MNE_COMPARE(run("mne_make_movie", {}).exitCode, 1);
    MNE_COMPARE(run("mne_make_movie", {"--stcin", scratch("missing")}).exitCode, 1);
    MNE_COMPARE(run("mne_make_movie", {"--inv", m_sInvFile, "--meas", m_sAveFile, "--set", "9"}).exitCode, 1);
    MNE_COMPARE(run("mne_make_movie", {"--inv", scratch("missing-inv.fif"), "--meas", m_sAveFile}).exitCode, 1);
    MNE_COMPARE(run("mne_make_movie", {"--inv", m_sInvFile, "--meas", scratch("missing-ave.fif")}).exitCode, 1);
    const std::string prefix = scratch("bad");
    MatrixXd data = MatrixXd::Ones(2, 2);
    VectorXi vertices(2);
    vertices << 0, 1;
    MNE_VERIFY(SourceEstimate(data, make_indices<VertexIndex>(vertices), 0.0f, 0.01f).write((prefix + "-lh.stc")));
    MNE_COMPARE(run("mne_make_movie", {"--stcin", prefix, "--label", scratch("missing.label"), "--labelout", scratch("x.txt")}).exitCode, 1);
    // The right-hemisphere label has no source in an estimate of the left hemisphere only
    MNE_COMPARE(run("mne_make_movie", {"--stcin", prefix, "--label", fixture("rh.transversetemporal.label"), "--labelout", scratch("x.txt")}).exitCode, 1);
    MNE_COMPARE(run("mne_make_movie", {"--stcin", prefix, "--png", prefix}).exitCode, 1);
    MNE_COMPARE(run("mne_make_movie", {"--stcin", prefix, "--subject", "sample", "--subjects-dir", m_sTestData + "subjects", "--surface", "nosuch", "--png", prefix}).exitCode, 1);
}

//=============================================================================================================
// mne_map_data
//=============================================================================================================

void TestToolInverseEstimates::testMapDataMatchesPython()
{
    // The MNE estimate of each set projected through the forward solution onto the target's channels, with the
    // operator of --inv and with the one made from an identity noise covariance when --inv is omitted
    const std::string target = m_sTestData + "MEG/sample/sample_audvis_trunc_raw.fif";
    const JSONValue& oracle = m_oracle["map_data"];
    for (const auto& [key, withInv] : {std::pair{"inv", true}, std::pair{"identity", false}}) {
        const std::string out = scratch(std::format("mapped-{}-ave.fif", key));
        mne::StringList args = {"--from", m_sAveFile, "--to", target, "--fwd", m_sFwdFile, "--out", out, "--snr", "3"};
        if (withInv)
            args.push_back("--inv");
        args.push_back(m_sInvFile);
        const Result result = run("mne_map_data", args);
        MNE_VERIFY2(result.exitCode == 0, result.output);

        auto set = read_evokeds(out);
        MNE_VERIFY(set.has_value());
        MNE_COMPARE(set->evoked.size(), std::size_t(4));
        auto mapped = read_evoked(out, 0, {}, false);
        MNE_VERIFY(mapped.has_value());
        MNE_COMPARE(mapped->info.nchan, oracle["nchan"].to_int());
        MNE_COMPARE(mapped->data.rows(), static_cast<Index>(mapped->info.nchan));

        const JSONArray& channels = oracle["channels"].to_array();
        const JSONArray& values = oracle[key].to_array();
        const std::vector<double> cols = doubles(oracle["cols"]);
        double maxError = 0.0;
        double maxValue = 0.0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            const auto it = std::ranges::find(mapped->info.ch_names, std::string(channels[i].to_string()));
            MNE_VERIFY(it != mapped->info.ch_names.end());
            const Index row = std::distance(mapped->info.ch_names.begin(), it);
            const std::vector<double> expected = doubles(values[i]);
            for (std::size_t j = 0; j < cols.size(); ++j) {
                maxError = std::max(maxError, std::abs(mapped->data(row, static_cast<Index>(cols[j])) - expected[j]));
                maxValue = std::max(maxValue, std::abs(expected[j]));
            }
        }
        MNE_VERIFY2(maxError < kTolerance * maxValue, std::format("{}: {} of {}", key, maxError, maxValue));
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testMapDataRejectsBadInput()
{
    const std::string target = m_sTestData + "MEG/sample/sample_audvis_trunc_raw.fif";
    const std::string out = scratch("rejected-ave.fif");
    MNE_COMPARE(run("mne_map_data", {"--from", m_sAveFile, "--to", target, "--fwd", m_sFwdFile}).exitCode, 1);
    MNE_COMPARE(run("mne_map_data", {"--from", scratch("missing-ave.fif"), "--to", target, "--fwd", m_sFwdFile, "--out", out}).exitCode, 1);
    MNE_COMPARE(run("mne_map_data", {"--from", m_sAveFile, "--to", scratch("missing.fif"), "--fwd", m_sFwdFile, "--out", out}).exitCode, 1);
    MNE_COMPARE(run("mne_map_data", {"--from", m_sAveFile, "--to", target, "--fwd", scratch("missing-fwd.fif"), "--out", out}).exitCode, 1);
    // A readable FIFF file without measurement info is not a usable target.
    const auto noInfo = run("mne_map_data", {"--from", m_sAveFile, "--to", m_sTestData + "MEG/sample/sample_audvis-cov.fif", "--fwd", m_sFwdFile, "--out", out});
    MNE_VERIFY2(noInfo.exitCode == 1 && noInfo.output.contains("measurement info"), noInfo.output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));

    // The eight-source forward cannot be applied to the sample's oct-6 inverse.
    const auto mismatch = run("mne_map_data", {"--from", m_sAveFile, "--to", target, "--fwd", fixture("../../test_tool_forward_surface/data/fwd_a-fwd.fif"), "--inv", m_sInvFile, "--out", out});
    MNE_VERIFY2(mismatch.exitCode == 1 && mismatch.output.contains("sources of the inverse"), mismatch.output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));

    // A source evoked with only a single sensor cannot supply the inverse channels.
    auto evoked = read_evoked(mne::path_from_utf8(m_sAveFile), 0, {}, false);
    MNE_VERIFY(evoked && !evoked->info.ch_names.empty());
    EvokedSet subset;
    subset.evoked.push_back(evoked->pick_channels({evoked->info.ch_names.front()}));
    subset.info = subset.evoked.front().info;
    subset.info.projs.clear();
    MNE_COMPARE(subset.info.nchan, 1);
    const std::string from = scratch("one-channel-ave.fif");
    MNE_VERIFY(write_evokeds(mne::path_from_utf8(from), subset));
    const auto missing = run("mne_map_data", {"--from", from, "--to", target, "--fwd", m_sFwdFile, "--inv", m_sInvFile, "--out", out});
    MNE_VERIFY2(missing.exitCode == 1 && missing.output.contains("inverse-operator channels"), missing.output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));

    // The target measurement info lacks the EEG channels of the forward solution
    const Result result = run("mne_map_data", {"--from", m_sAveFile, "--to", m_sTestData + "MEG/sample/test_hpiFit_raw.fif", "--fwd", m_sFwdFile, "--inv", m_sInvFile, "--out", out});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.output.contains("has no channel"));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));
}

//=============================================================================================================

void TestToolInverseEstimates::testAverageEstimates()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath("mne_average_estimates"))))
        MNE_SKIP("mne_average_estimates not built");

    MNE_VERIFY(writeEstimate("a", "time,79,81\n-0.1,2,-4\n0,6,8\n"));
    MNE_VERIFY(writeEstimate("b", "time,79,81\n-0.1,6,4\n0,-2,0\n"));
    MNE_VERIFY(writeEstimate("short", "time,79,81\n-0.1,2,-4\n"));
    const auto average = [this](const std::string& out) {
        return run("mne_average_estimates", {"--desc", "weights.txt", "--out", out});
    };
    const auto reject = [&](std::string_view description, std::string_view diagnostic) {
        MNE_VERIFY(mne::test::write_file(scratch("weights.txt"), description));
        const auto result = average("rejected.stc");
        MNE_VERIFY2(result.exitCode == 1 && result.output.contains(diagnostic), result.output);
        MNE_VERIFY(!std::filesystem::exists(m_scratch.file_path("rejected.stc")));
    };
    reject("# no estimates\n\n", "no entries");
    reject("1 a.stc\n2\n", "line 2");
    reject("bad a.stc\n", "weight");
    reject("1 a.stc\n1 missing.stc\n", "missing.stc");
    reject("1 a.stc\n1 short.stc\n", "dimension");
    reject("1 a.stc\n-1 b.stc\n", "zero");

    MNE_VERIFY(mne::test::write_file(scratch("weights.txt"), "# (a + 3b) / 4\n1 a.stc\n3 b.stc\n"));
    const auto result = average("mean.stc");
    MNE_VERIFY2(result.exitCode == 0, result.output);
    const auto mean = readStc(scratch("mean.stc"));
    MNE_VERIFY(mean.vertices == std::vector<VertexIndex>({VertexIndex(79), VertexIndex(81)}));
    MNE_COMPARE(mean.data.rows(), 2);
    MNE_COMPARE(mean.data.cols(), 2);
    MNE_COMPARE(mean.tmin, -0.1f);
    MNE_COMPARE(mean.tstep, 0.1f);
    MNE_COMPARE(mean.data(0, 0), 5.0);
    MNE_COMPARE(mean.data(1, 0), 2.0);
    MNE_COMPARE(mean.data(0, 1), 0.0);
    MNE_COMPARE(mean.data(1, 1), 2.0);
}

//=============================================================================================================

void TestToolInverseEstimates::testProcessStcScaling()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath("mne_process_stc"))))
        MNE_SKIP("mne_process_stc not built");

    MNE_VERIFY(writeEstimate("scale", "time,79,81\n0,-4,2\n"));
    const mne::StringList base{"--in", "scale.stc"};
    const auto noOutput = run("mne_process_stc", base);
    MNE_VERIFY2(noOutput.exitCode == 1 && noOutput.output.contains("--outasc"), noOutput.output);
    for (const char* option : {"--scaleby", "--scaleto"}) {
        const auto bad = run("mne_process_stc", base + mne::StringList{option, "invalid", "--out", "invalid.stc", "--outasc", "invalid.txt"});
        MNE_VERIFY2(bad.exitCode == 1 && bad.output.contains(option), bad.output);
        MNE_VERIFY(!std::filesystem::exists(m_scratch.file_path("invalid.stc")));
        MNE_VERIFY(!std::filesystem::exists(m_scratch.file_path("invalid.txt")));
    }

    // Zeroing before normalization must not introduce NaNs or drop vertices.
    const auto result = run("mne_process_stc", base + mne::StringList{"--scaleby", "0", "--scaleto", "5", "--out", "zero.stc"});
    MNE_VERIFY2(result.exitCode == 0 && result.output.contains("maximum is zero"), result.output);
    const auto zero = readStc(scratch("zero.stc"));
    MNE_VERIFY(zero.vertices == std::vector<VertexIndex>({VertexIndex(79), VertexIndex(81)}));
    MNE_COMPARE(zero.data.cols(), 1);
    MNE_COMPARE(zero.data(0, 0), 0.0);
    MNE_COMPARE(zero.data(1, 0), 0.0);
}

//=============================================================================================================

void TestToolInverseEstimates::testUniformStcEmptySelection()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath("mne_make_uniform_stc"))))
        MNE_SKIP("mne_make_uniform_stc not built");

    // Keep the MRI grid intact but deselect every source.
    auto spaces = SourceSpaces::read(mne::path_from_utf8(fixture("../../test_fwd_source_space_ops_python/data/sample-vol25-src.fif")), false);
    MNE_VERIFY(spaces && spaces->size() == 1);
    auto& grid = (*spaces)[0];
    MNE_VERIFY(grid.nuse > 0);
    std::ranges::fill(grid.inuse, 0);
    grid.rearrange_source_space();
    MNE_VERIFY(spaces->write(m_scratch.file_path("inactive-src.fif")));
    const auto result = run("mne_make_uniform_stc", {"--src", "inactive-src.fif", "--out", "inactive.stc"});
    MNE_VERIFY2(result.exitCode == 1 && result.output.contains("in-use vertices"), result.output);
    MNE_VERIFY(!std::filesystem::exists(m_scratch.file_path("inactive.stc")));
}

//=============================================================================================================

void TestToolInverseEstimates::testVolumeOverlay()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath("mne_volume_data2mri"))))
        MNE_SKIP("mne_volume_data2mri not built");

    const mne::StringList base{"--src", fixture("../../test_fwd_source_space_ops_python/data/sample-vol25-src.fif")};
    MNE_VERIFY(writeEstimate("volume", "time,79,81\n0,-2.5,3.25\n0.01,0,0\n"));
    const auto estimate = readStc(scratch("volume.stc"));
    MNE_VERIFY(estimate.write_w(m_scratch.file_path("volume.w")));
    const auto result = run("mne_volume_data2mri", base + mne::StringList{"--w", "volume.w", "--out", "overlay.txt"});
    MNE_VERIFY2(result.exitCode == 0, result.output);
    // MRI coordinates in metres for these grid vertices, from MNE-Python 1.13.2 read_source_spaces.
    const std::vector<std::vector<double>> expected{{79, -0.025, -0.05, -0.025, -2.5}, {81, 0.025, -0.05, -0.025, 3.25}};
    MNE_VERIFY(numberLines(scratch("overlay.txt")) == expected);

    const auto reject = [&](const mne::StringList& args, std::string_view diagnostic) {
        const auto failed = run("mne_volume_data2mri", base + args + mne::StringList{"--out", "rejected.txt"});
        MNE_VERIFY2(failed.exitCode == 1 && failed.output.contains(diagnostic), failed.output);
        MNE_VERIFY(!std::filesystem::exists(m_scratch.file_path("rejected.txt")));
    };
    reject({}, "--stc");
    reject({"--w", "missing.w"}, "missing.w");
    reject({"--stc", "missing.stc"}, "missing.stc");
    reject({"--stc", "volume.stc", "--tpoint", "2"}, "out of range");
    reject({"--stc", "volume.stc", "--tpoint", "1"}, "No matching");
}

//=============================================================================================================
// mne_smooth
//=============================================================================================================

void TestToolInverseEstimates::testSmoothMatchesOracle()
{
    // Two steps of neighbour averaging on the left white surface, read from the surface or from the source space
    const JSONDocument oracle = readJson(fixture("smooth_oracle.json"));
    const std::vector<double> vertices = doubles(oracle["vertices"]);
    const std::vector<double> values = doubles(oracle["values"]);
    const mne::StringList sources[] = {{"--surf", m_sTestData + "subjects/sample/surf/lh.white"}, {"--src", m_sTestData + "subjects/sample/bem/sample-oct-6-src.fif"}};
    for (const mne::StringList& source : sources) {
        const std::string out = scratch("smoothed.txt");
        const Result result = run("mne_smooth", source + mne::StringList{"--stc", fixture("smooth_input.txt"), "--out", out, "--smooth", "2"});
        MNE_VERIFY2(result.exitCode == 0, result.output);
        MNE_VERIFY(result.output.contains(std::format("{} vertices", oracle["nvert"].to_int())));
        const std::vector<std::vector<double>> lines = numberLines(out);
        MNE_COMPARE(lines.size(), vertices.size());
        for (std::size_t i = 0; i < lines.size(); ++i) {
            MNE_COMPARE(lines[i][0], vertices[i]);
            MNE_VERIFY2(std::abs(lines[i][1] - values[i]) <= 1e-9 * std::max(1.0, std::abs(values[i])), source.front());
        }
    }
}

//=============================================================================================================

void TestToolInverseEstimates::testSmoothRejectsBadInput()
{
    const std::string surf = m_sTestData + "subjects/sample/surf/lh.white";
    const std::string input = fixture("smooth_input.txt");
    const std::string out = scratch("smooth-rejected.txt");
    MNE_COMPARE(run("mne_smooth", {"--stc", input, "--out", out}).exitCode, 1);
    MNE_COMPARE(run("mne_smooth", {"--surf", surf, "--out", out}).exitCode, 1);
    MNE_COMPARE(run("mne_smooth", {"--surf", surf, "--stc", input}).exitCode, 1);
    MNE_COMPARE(run("mne_smooth", {"--surf", scratch("missing.white"), "--stc", input, "--out", out}).exitCode, 1);
    MNE_COMPARE(run("mne_smooth", {"--src", scratch("missing-src.fif"), "--stc", input, "--out", out}).exitCode, 1);
    MNE_COMPARE(run("mne_smooth", {"--surf", surf, "--stc", scratch("missing.txt"), "--out", out}).exitCode, 1);
    MNE_COMPARE(run("mne_smooth", {"--surf", surf, "--stc", input, "--out", scratch("no-such-dir/out.txt")}).exitCode, 1);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolInverseEstimates, MNE_TEST(testRawInverseRawDataMatchesPython), MNE_TEST(testRawInverseEvokedMatchesPython), MNE_TEST(testRawInverseLabelsMatchPython), MNE_TEST(testRawInverseLabelDirMatchesPython), MNE_TEST(testRawInverseRejectsBadInput), MNE_TEST(testMakeMovieLabelsMatchPython), MNE_TEST(testMakeMovieFrames), MNE_TEST(testMakeMovieRejectsBadInput), MNE_TEST(testMapDataMatchesPython), MNE_TEST(testMapDataRejectsBadInput), MNE_TEST(testAverageEstimates), MNE_TEST(testProcessStcScaling), MNE_TEST(testUniformStcEmptySelection), MNE_TEST(testVolumeOverlay), MNE_TEST(testSmoothMatchesOracle), MNE_TEST(testSmoothRejectsBadInput))
