//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_forward_surface.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Runs the forward and surface tools as subprocesses and checks their outputs against MNE-Python.
 *
 * The oracles in data/ come from make_forward_surface_oracle.py in the pinned reference environment:
 *   - mne_fit_sphere_to_surf against the least-squares sphere of MNE-C's cost (and mne.bem._fit_sphere),
 *   - mne_make_morph_maps against mne.morph_map._make_morph_map,
 *   - mne_morph_labels against the nearest-vertex morph it documents (scipy KD-tree),
 *   - mne_volume_source_space against mne.setup_volume_source_space,
 *   - mne_forward_solution against mne.make_forward_solution with a sphere model,
 *   - mne_average_forward_solutions against mne.average_forward_solutions.
 * The additional CLI regressions use the tiny MNE-Python cortical, FLASH, watershed, MRI and CTF fixtures
 * of the other tool and library tests. Only the local FreeSurfer stub runs, never an installed FreeSurfer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#ifdef MNE_FREESURFER_STUB
#include "../common/freesurfer_stub.h"
#endif
#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include "../common/test_files.h"
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/fwd/bem/conductor_model.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/surface/morph_map.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <utility>
#include <format>
#include <vector>
#include <string>
#include <filesystem>
#include <memory>
#include <chrono>
#include <system_error>
#include <string_view>
#include <sstream>

//=============================================================================================================

namespace
{

// A file in the fixture directory
std::string dataFile(const std::string& name)
{
    return std::string(DATA_DIR) + "/" + name;
}

std::filesystem::path fsPath(const std::string& path)
{
    return mne::path_from_utf8(path);
}

// Writes a FreeSurfer triangle surface with the vertices in mm
bool writeSurface(const std::string& fileName, const Eigen::MatrixX3f& rrMm, const Eigen::MatrixX3i& tris)
{
    const std::unique_ptr<mne::FileByteStream> file = mne::FileByteStream::open(mne::path_from_utf8(fileName), mne::FileByteStream::Mode::Write);
    if (!file)
        return false;
    // Big-endian 4-byte integers and floats
    const std::string_view header = "\xff\xff\xfe"
                                    "created by test_tool_forward_surface\n\n";
    bool ok = file->write(header.data(), header.size()) == header.size();
    ok = ok && file->write_big_endian(static_cast<std::int32_t>(rrMm.rows())) && file->write_big_endian(static_cast<std::int32_t>(tris.rows()));
    for (Eigen::Index k = 0; k < rrMm.rows(); ++k)
        ok = ok && file->write_big_endian(rrMm(k, 0)) && file->write_big_endian(rrMm(k, 1)) && file->write_big_endian(rrMm(k, 2));
    for (Eigen::Index k = 0; k < tris.rows(); ++k)
        ok = ok && file->write_big_endian(static_cast<std::int32_t>(tris(k, 0))) && file->write_big_endian(static_cast<std::int32_t>(tris(k, 1))) &&
            file->write_big_endian(static_cast<std::int32_t>(tris(k, 2)));
    return ok;
}

/** The environment of a tool run, as a QProcessEnvironment: the test's with these variables set and these removed. */
struct ToolEnvironment
{
    std::vector<std::pair<std::string, std::string>> set;
    std::vector<std::string> removed;
};

/** The arguments of @p a followed by those of @p b, as QStringList::operator<<(). */
mne::StringList operator+(mne::StringList a, const mne::StringList& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// Copies a directory tree
bool copyTree(const std::string& from, const std::string& to)
{
    std::filesystem::create_directories(mne::path_from_utf8(to));
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(mne::path_from_utf8(from))) {
        const std::string source = mne::utf8_from_path(entry.path());
        const std::string target = to + "/" + mne::utf8_from_path(entry.path().filename());
        if (entry.is_directory() ? !copyTree(source, target) : !mne::test::copy_file(source, target))
            return false;
    }
    return true;
}

} // namespace

//=============================================================================================================
/**
 * @brief Subprocess oracle tests of the forward and surface tools.
 */
class TestToolForwardSurface
{
public:
    void initTestCase();
    void testFitSphere();
    void testFitSphereErrors();
    void testMakeMorphMaps();
    void testMorphLabels();
    void testVolumeSourceSpace();
    void testVolumeWriteFailures();
    void testEegLayout();
    void testAnnotationLabels();
    void testSurfaceSpacing();
    void testSphereArguments();
    void testConstantCollocation();
    void testFreeSurferLayers();
    void testMriDestinations();
    void testWatershedDestinations();
    void testFlashTriangulation();
    void testForwardSolution();
    void testForwardSolutionOptions();
    void testAverageForward();

private:
    std::string tool(const std::string& name) const;
    int run(const std::string& name, const mne::StringList& args, const ToolEnvironment& env = {});
    void compareForward(const std::string& made, const std::string& reference, bool fixed);

    mne::TemporaryDirectory m_tempDir;
    std::string m_sLastOutput; /**< Standard output and error of the last run(). */
    std::string m_sLastStdOut;
};

//=============================================================================================================

std::string TestToolForwardSurface::tool(const std::string& name) const
{
    const std::string appDir = mne::utf8_from_path(mne::executable_dir());
#ifdef _WIN32
    const std::string exe = name + ".exe";
#else
    const std::string& exe = name;
#endif
    for (const std::string& path : {appDir + "/../apps/" + exe, appDir + "/" + exe, appDir + "/../bin/" + exe}) {
        std::error_code error;
        if (std::filesystem::is_regular_file(mne::path_from_utf8(path), error))
            return mne::utf8_from_path(std::filesystem::canonical(mne::path_from_utf8(path), error));
    }
    return std::string();
}

//=============================================================================================================

int TestToolForwardSurface::run(const std::string& name, const mne::StringList& args, const ToolEnvironment& env)
{
    mne::ProcessOptions options;
    options.working_dir = m_tempDir.path();
    options.environment = env.set;
    options.removed_environment = env.removed;
    options.timeout = std::chrono::milliseconds(60000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(tool(name)), args, options);
    if (proc.timed_out) {
        return -1;
    }
    m_sLastOutput = proc.std_out + proc.std_err;
    m_sLastStdOut = proc.std_out;
    return proc.started && !proc.crashed ? proc.exit_code : -1;
}

//=============================================================================================================

void TestToolForwardSurface::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());
    for (const std::string& name : mne::StringList{"mne_fit_sphere_to_surf", "mne_make_morph_maps", "mne_morph_labels", "mne_volume_source_space",
                                                   "mne_forward_solution", "mne_average_forward_solutions"})
        MNE_VERIFY2(!tool(name).empty(), (name + " not found"));
}

//=============================================================================================================

void TestToolForwardSurface::testFitSphere()
{
    // Reference: line 2 is the geometric fit (MNE-C's cost), line 3 mne.bem._fit_sphere's algebraic fit [m]
    std::ifstream in(fsPath(dataFile("sphere_fit_reference.txt")));
    std::string comment;
    std::getline(in, comment);
    Eigen::Vector4d geometric, algebraic;
    in >> geometric(0) >> geometric(1) >> geometric(2) >> geometric(3) >> algebraic(0) >> algebraic(1) >> algebraic(2) >> algebraic(3);
    MNE_VERIFY(in.good());

    for (const std::string& input : mne::StringList{dataFile("sphere_fit.surf"), dataFile("sphere_fit-bem.fif")}) {
        const std::string out = mne::utf8_from_path(m_tempDir.file_path("sphere.txt"));
        MNE_COMPARE(run("mne_fit_sphere_to_surf", {"--surf", input, "--out", out}), 0);
        std::ifstream result(fsPath(out));
        Eigen::Vector4d fit;
        result >> fit(0) >> fit(1) >> fit(2) >> fit(3);
        MNE_VERIFY(!result.fail());
        // Within 0.2 mm of the same cost's optimum and of MNE-Python's algebraic fit: the simplex stops at a
        // relative cost change of 1e-5, as in MNE-C, which leaves the centre 65 um off on Linux
        MNE_VERIFY2((fit - geometric).cwiseAbs().maxCoeff() < 2e-4, (input + ": " + m_sLastOutput));
        MNE_VERIFY2((fit - algebraic).cwiseAbs().maxCoeff() < 2e-4, input);
    }
}

//=============================================================================================================

void TestToolForwardSurface::testFitSphereErrors()
{
    MNE_VERIFY(run("mne_fit_sphere_to_surf", {"--surf", dataFile("sphere_fit.surf")}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Both --surf and --out are required."));
    MNE_VERIFY(run("mne_fit_sphere_to_surf", {"--surf", mne::utf8_from_path(m_tempDir.file_path("missing.surf")), "--out", mne::utf8_from_path(m_tempDir.file_path("x.txt"))}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot read surface"));

    const std::string tiny = mne::utf8_from_path(m_tempDir.file_path("tiny.surf"));
    Eigen::MatrixX3f rr(3, 3);
    rr << 0, 0, 0, 10, 0, 0, 0, 10, 0;
    Eigen::MatrixX3i tris(1, 3);
    tris << 0, 1, 2;
    MNE_VERIFY(writeSurface(tiny, rr, tris));
    MNE_VERIFY(run("mne_fit_sphere_to_surf", {"--surf", tiny, "--out", mne::utf8_from_path(m_tempDir.file_path("x.txt"))}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Need at least 4 vertices"));

    MNE_VERIFY(run("mne_fit_sphere_to_surf", {"--surf", dataFile("sphere_fit.surf"), "--out", mne::utf8_from_path(m_tempDir.file_path("no/dir/x.txt"))}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot open output file"));
}

//=============================================================================================================

void TestToolForwardSurface::testMakeMorphMaps()
{
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_maps"));
    MNE_VERIFY(copyTree(dataFile("subjects"), subjectsDir));
    const ToolEnvironment env{.set = {{"SUBJECTS_DIR", subjectsDir}}, .removed = {}};

    // Without --out the maps go to $SUBJECTS_DIR/morph-maps, as in MNE-C and MNE-Python
    MNE_COMPARE(run("mne_make_morph_maps", {"--from", "from", "--to", "to"}, env), 0);
    const std::string out = subjectsDir + "/morph-maps/from-to-morph.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(out)));

    for (int hemi = 0; hemi < 2; ++hemi) {
        const std::array<std::pair<std::string, std::string>, 2> directions = {{{"from", "to"}, {"to", "from"}}};
        for (const auto& [from, to] : directions) {
            auto made = mne::MorphMap::read(fsPath(out), from, to, hemi);
            auto reference = mne::MorphMap::read(fsPath(dataFile("from-to-morph.fif")), from, to, hemi);
            MNE_VERIFY(made.has_value());
            MNE_VERIFY(reference.has_value());
            const Eigen::SparseMatrix<double> a = made->toEigen();
            const Eigen::SparseMatrix<double> b = reference->toEigen();
            MNE_COMPARE(a.rows(), b.rows());
            MNE_COMPARE(a.cols(), b.cols());
            MNE_VERIFY2(Eigen::MatrixXd(a - b).cwiseAbs().maxCoeff() < 1e-5, std::format("{} {}->{}", hemi, from.c_str(), to.c_str()));
        }
    }

    // Errors: missing subjects, no subjects directory, an output that cannot be written
    MNE_VERIFY(run("mne_make_morph_maps", {"--from", "from"}, env) != 0);
    MNE_VERIFY(m_sLastOutput.contains("--from and --to are required."));
    MNE_VERIFY(run("mne_make_morph_maps", {"--from", "from", "--to", "nobody", "--out", mne::utf8_from_path(m_tempDir.file_path("x-morph.fif"))}, env) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot read the lh.sphere.reg surfaces."));
    const ToolEnvironment noDir{.set = {}, .removed = {"SUBJECTS_DIR"}};
    MNE_VERIFY(run("mne_make_morph_maps", {"--from", "from", "--to", "to"}, noDir) != 0);
    MNE_VERIFY(m_sLastOutput.contains("$SUBJECTS_DIR not set."));
    MNE_VERIFY(run("mne_make_morph_maps", {"--from", "from", "--to", "to", "--out", mne::utf8_from_path(m_tempDir.file_path("no/dir/x-morph.fif"))}, env) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot write"));
}

//=============================================================================================================

void TestToolForwardSurface::testMorphLabels()
{
    const std::string subjectsDir = dataFile("subjects");
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("morphed-lh.label"));
    MNE_COMPARE(run("mne_morph_labels", {"--from", "from", "--to", "to", "--subjects_dir", subjectsDir, "--hemi", "lh", "--label", dataFile("lh.input.label"), "--out", out}),
                0);

    // The nearest "to" vertices of the label's vertices on lh.sphere.reg, at their lh.white positions (in mm on disk)
    mne::Label made, reference;
    MNE_VERIFY(mne::Label::read(fsPath(out), made));
    MNE_VERIFY(mne::Label::read(fsPath(dataFile("morphed-lh.label")), reference));
    MNE_VERIFY(made.vertices == reference.vertices);
    MNE_VERIFY2((made.pos - reference.pos).cwiseAbs().maxCoeff() < 1e-7f, m_sLastOutput);

    // Errors: every required option, the subjects directory, and each input
    const mne::StringList full = {"--from", "from", "--to", "to", "--subjects_dir", subjectsDir, "--hemi", "lh",
                                  "--label", dataFile("lh.input.label"), "--out", out};
    const std::vector<std::pair<int, std::string>> dropped = {{0, "--from and --to are required."}, {6, "--hemi is required."}, {8, "--label is required."}, {10, "--out is required."}};
    for (const auto& [index, message] : dropped) {
        mne::StringList args = full;
        args.erase(args.begin() + index, args.begin() + index + 2);
        MNE_VERIFY2(run("mne_morph_labels", args) != 0, message);
        MNE_VERIFY2(m_sLastOutput.contains(message), m_sLastOutput);
    }
    const ToolEnvironment noDir{.set = {}, .removed = {"SUBJECTS_DIR"}};
    mne::StringList args = full;
    args.erase(args.begin() + 4, args.begin() + 6);
    MNE_VERIFY(run("mne_morph_labels", args, noDir) != 0);
    MNE_VERIFY(m_sLastOutput.contains("$SUBJECTS_DIR not set."));

    const std::vector<std::pair<mne::StringList, std::string>> inputs = {
        {{"--from", "nobody", "--to", "to"}, "Cannot read source sphere"},
        {{"--from", "from", "--to", "nobody"}, "Cannot read dest sphere"},
        {{"--from", "to", "--to", "from"}, "Cannot read dest white surface"},
    };
    for (const auto& [subjects, message] : inputs) {
        MNE_VERIFY(run("mne_morph_labels", (subjects + mne::StringList(full.begin() + 4, full.end()))) != 0);
        MNE_VERIFY2(m_sLastOutput.contains(message), m_sLastOutput);
    }
    mne::StringList badLabel = full;
    badLabel[9] = mne::utf8_from_path(m_tempDir.file_path("missing-lh.label"));
    MNE_VERIFY(run("mne_morph_labels", badLabel) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot read label"));
    // Reject a label from a different mesh before opening the existing output.
    MNE_VERIFY(mne::test::write_file(badLabel[9], "# invalid vertex\n1\n999999 0 0 0 1\n"));
    const auto saved = mne::test::read_file(out);
    MNE_COMPARE(run("mne_morph_labels", badLabel + mne::StringList{"--json"}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("outside the source sphere"), m_sLastOutput);
    MNE_COMPARE(mne::test::read_file(out), saved);
    mne::StringList badOut = full;
    badOut[11] = mne::utf8_from_path(m_tempDir.file_path("no/dir/out-lh.label"));
    MNE_VERIFY(run("mne_morph_labels", badOut) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot write"));
}

//=============================================================================================================

void TestToolForwardSurface::testVolumeSourceSpace()
{
    // The inner skull is the second surface of the BEM; grid, mindist and exclude as in the generator
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("vol-src.fif"));
    MNE_COMPARE(run("mne_volume_source_space", {"--bem", dataFile("vol_bem.fif"), "--grid", "20", "--mindist", "5", "--exclude", "11", "--out", out}), 0);

    auto made = mne::SourceSpaces::read(fsPath(out), false);
    MNE_VERIFY2(made.has_value(), m_sLastOutput);
    auto reference = mne::SourceSpaces::read(fsPath(dataFile("vol-src-reference.fif")), false);
    MNE_VERIFY(reference.has_value());
    MNE_COMPARE(made->size(), 1);
    const mne::SourceSpace& sp = (*made)[0];
    const mne::SourceSpace& ref = (*reference)[0];
    MNE_COMPARE(sp.coord_frame, FIFFV_COORD_MRI);
    MNE_COMPARE(sp.type, FIFFV_MNE_SPACE_VOLUME);
    MNE_COMPARE(sp.np, ref.np);
    MNE_COMPARE(sp.nuse, ref.nuse);
    MNE_VERIFY(sp.vertno == ref.vertno);
    MNE_VERIFY((sp.rr - ref.rr).cwiseAbs().maxCoeff() < 1e-6f);

    // Errors
    MNE_VERIFY(run("mne_volume_source_space", {"--out", out}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("--bem is required."));
    MNE_VERIFY(run("mne_volume_source_space", {"--bem", dataFile("vol_bem.fif")}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("--out is required."));
    MNE_VERIFY(run("mne_volume_source_space", {"--bem", mne::utf8_from_path(m_tempDir.file_path("missing-bem.fif")), "--out", out}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot read BEM"));
    MNE_VERIFY(run("mne_volume_source_space", {"--bem", dataFile("vol_bem.fif"), "--out", mne::utf8_from_path(m_tempDir.file_path("no/dir/vol-src.fif"))}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Cannot write output file"));
}

//=============================================================================================================

void TestToolForwardSurface::testVolumeWriteFailures()
{
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("empty-src.fif"));
    const mne::StringList args = {"--bem", dataFile("vol_bem.fif"), "--out", out};
    // A -95 mm step used to leave an empty z interval and a header-only FIFF file.
    for (const std::string& grid : mne::StringList{"-95", "0", "invalid", "nan", "inf", "1e-50"}) {
        MNE_COMPARE(run("mne_volume_source_space", args + mne::StringList{"--grid", grid}), 1);
        MNE_VERIFY2(m_sLastOutput.contains(grid == "1e-50" ? "--grid is too small" : "--grid must be a finite, positive spacing"), m_sLastOutput);
        MNE_VERIFY(!m_sLastOutput.contains("Written volume source space"));
        MNE_VERIFY(!std::filesystem::exists(fsPath(out)));
    }
    for (const std::string& flag : mne::StringList{"--exclude", "--mindist"}) {
        for (const std::string& value : mne::StringList{"-1", "nan", "invalid"}) {
            MNE_COMPARE(run("mne_volume_source_space", args + mne::StringList{"--json", flag, value}), 1);
            MNE_VERIFY2(m_sLastOutput.contains("nonnegative distances"), m_sLastOutput);
            MNE_VERIFY(!std::filesystem::exists(fsPath(out)));
        }
    }
    MNE_VERIFY(mne::test::write_file(out, "original"));
    for (const std::string& grid : mne::StringList{"-95", "1e-10", "0.01"}) {
        MNE_COMPARE(run("mne_volume_source_space", args + mne::StringList{"--grid", grid}), 1);
        MNE_COMPARE(mne::test::read_file(out), std::string("original"));
    }

#ifndef _WIN32
    // A separate write-only probe would truncate the old output before the FIFF read/write open failed.
    std::filesystem::permissions(fsPath(out), std::filesystem::perms::owner_write);
    if (!std::ifstream(fsPath(out))) { // Privileged processes can still read it.
        MNE_COMPARE(run("mne_volume_source_space", args + mne::StringList{"--grid", "20"}), 1);
        MNE_VERIFY2(m_sLastOutput.contains("Cannot write output file: " + out), m_sLastOutput);
        std::filesystem::permissions(fsPath(out), std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
        MNE_COMPARE(mne::test::read_file(out), std::string("original"));
    }
#endif
}

//=============================================================================================================

void TestToolForwardSurface::testEegLayout()
{
    if (tool("mne_make_eeg_layout").empty())
        MNE_SKIP("mne_make_eeg_layout not built");
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("electrodes.lout"));
    const std::string meg = dataFile("../../test_fwd_ctf_comp_python/data/ctf_grade0_raw.fif");
    MNE_COMPARE(run("mne_make_eeg_layout", {"--fif", meg, "--out", out}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("No EEG channels found"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(out)));

    const mne::StringList args = {"--fif", dataFile("fwd_meas.fif"), "--width", "6.5", "--height", "3.5", "--out"};
    MNE_COMPARE(run("mne_make_eeg_layout", args + mne::StringList{out + "/blocked.lout"}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Cannot open output file"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(out)));
    for (const auto& invalid : {mne::StringList{"--width", "0"}, mne::StringList{"--height", "nan"}}) {
        MNE_COMPARE(run("mne_make_eeg_layout", mne::StringList{"--fif", dataFile("fwd_meas.fif"), "--out", out, "--json"} + invalid), 1);
        MNE_VERIFY(m_sLastStdOut.empty());
        MNE_VERIFY(!std::filesystem::exists(fsPath(out)));
    }
    MNE_COMPARE(run("mne_make_eeg_layout", args + mne::StringList{out, "--json"}), 0);
    const auto result = mne::JSONDocument::from_json(m_sLastStdOut).object();
    MNE_COMPARE(result.value("unit").to_string(), std::string("layout"));
    MNE_COMPARE(result.value("output").to_string(), out);
    MNE_COMPARE(result.value("width").to_double(), 6.5);
    MNE_COMPARE(result.value("height").to_double(), 3.5);
    const auto channels = result.value("channels").to_array();
    MNE_COMPARE(channels.size(), 6);
    // MNE-Python 1.13.2 read_info: centre only EEG positions, scale the horizontal unit
    // directions by the polar angles, then map each axis independently onto [5, 95].
    std::ifstream layout(fsPath(out));
    const std::array<std::pair<double, double>, 6> projected = {{{14.152487, 95}, {5, 73.944265}, {70.749189, 62.674956}, {65.943070, 33.112293}, {95, 15.580511}, {93.938407, 5}}};
    int index = 0;
    for (const auto& [expectedX, expectedY] : projected) {
        int number = 0, channel = 0;
        double x = 0, y = 0, width = 0, height = 0;
        std::string kind;
        MNE_VERIFY(layout >> number >> x >> y >> width >> height >> kind >> channel);
        MNE_COMPARE(number, index + 1);
        MNE_COMPARE(kind, std::string("EEG"));
        MNE_COMPARE(channel, 10 * index + 1);
        const auto& row = channels.at(index);
        MNE_COMPARE(row["index"].to_int(), number);
        MNE_VERIFY(std::abs(row["x"].to_double() - expectedX) < 0.0001);
        MNE_VERIFY(std::abs(row["y"].to_double() - expectedY) < 0.0001);
        // The layout stores hundredths; allow half a step plus float projection error.
        MNE_VERIFY(std::abs(x - expectedX) < 0.0051);
        MNE_VERIFY(std::abs(y - expectedY) < 0.0051);
        MNE_COMPARE(width, 6.5);
        MNE_COMPARE(height, 3.5);
        ++index;
    }
    MNE_VERIFY((layout >> std::ws).eof());
}

//=============================================================================================================

void TestToolForwardSurface::testAnnotationLabels()
{
    if (tool("mne_annot2labels").empty())
        MNE_SKIP("mne_annot2labels not built");
    const std::string subjects = mne::utf8_from_path(m_tempDir.file_path("annot"));
    const std::string labels = subjects + "/tiny/label";
    const mne::StringList args = {"--subject", "tiny", "--hemi", "lh"};
    MNE_COMPARE(run("mne_annot2labels", args, {{}, {"SUBJECTS_DIR"}}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("--subjects_dir or $SUBJECTS_DIR is required"), m_sLastOutput);

    const std::string tiny = dataFile("../../test_tool_screenshot_regression/data/subjects/tiny");
    MNE_VERIFY(copyTree(tiny + "/surf", subjects + "/tiny/surf"));
    const ToolEnvironment env = {{{"SUBJECTS_DIR", subjects}}, {}};
    MNE_COMPARE(run("mne_annot2labels", args, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Cannot read annotation") && m_sLastOutput.contains("lh.aparc.annot"), m_sLastOutput);
    MNE_VERIFY(std::filesystem::is_empty(fsPath(labels)));
    MNE_VERIFY(mne::test::copy_file(tiny + "/label/lh.aparc.annot", labels + "/lh.aparc.annot"));
    const std::string blocked = labels + "/lh.aparc.annot";
    MNE_COMPARE(run("mne_annot2labels", args + mne::StringList{"--outdir", blocked}, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Cannot write label file"), m_sLastOutput);
    MNE_COMPARE(run("mne_annot2labels", args, env), 0);
    // MNE-Python's four y/z quadrants partition the 642 vertices of the left ico-3.
    const auto surface = mne::FreeSurferSurface::read_geometry(fsPath(tiny + "/surf/lh.white"));
    MNE_VERIFY(surface && surface->rr.rows() == 642);
    std::array<bool, 642> seen{};
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(fsPath(labels))) {
        if (entry.path().extension() != ".label")
            continue;
        ++files;
        const std::string name = mne::utf8_from_path(entry.path().filename());
        MNE_VERIFY(name.ends_with("-lh.label") && !name.ends_with("-lh-lh.label"));
        mne::Label loaded;
        MNE_VERIFY(mne::Label::read(entry.path(), loaded));
        MNE_COMPARE(loaded.hemi, 0);
        std::ifstream label(entry.path());
        std::string comment;
        std::getline(label, comment);
        int count = 0;
        MNE_VERIFY(label >> count && count > 0);
        MNE_COMPARE(loaded.vertices.size(), count);
        for (int i = 0; i < count; ++i) {
            std::size_t vertex = 0;
            double x = 0, y = 0, z = 0, value = 0;
            MNE_VERIFY(label >> vertex >> x >> y >> z >> value);
            MNE_COMPARE(value, 0.0);
            MNE_VERIFY(vertex < seen.size() && !seen[vertex]);
            seen[vertex] = true;
            MNE_COMPARE(loaded.vertices(i), vertex);
            const std::array positionMm = {x, y, z};
            for (int axis = 0; axis < 3; ++axis) {
                const double expectedMm = surface->rr_mm(vertex, axis);
                MNE_VERIFY(std::abs(positionMm[axis] - expectedMm) < 1e-4);
                MNE_VERIFY(std::abs(loaded.pos(i, axis) - 1e-3 * expectedMm) < 1e-7);
            }
            const bool anterior = surface->rr(vertex, 1) >= 0;
            const bool superior = surface->rr(vertex, 2) >= 0;
            MNE_VERIFY(x < 0 && (y >= 0) == anterior && (z >= 0) == superior);
            MNE_VERIFY(name.starts_with(superior ? (anterior ? "frontal" : "parietal") : (anterior ? "temporal" : "occipital")));
        }
        MNE_VERIFY((label >> std::ws).eof());
    }
    MNE_COMPARE(files, 4);
    MNE_VERIFY(std::ranges::all_of(seen, [](bool present) { return present; }));
}

//=============================================================================================================

void TestToolForwardSurface::testSurfaceSpacing()
{
    if (tool("mne_make_source_space").empty())
        MNE_SKIP("mne_make_source_space not built");
    const std::string subjects = mne::utf8_from_path(m_tempDir.file_path("spacing"));
    MNE_VERIFY(copyTree(dataFile("../../test_tool_screenshot_regression/data/subjects/tiny/surf"), subjects + "/tiny/surf"));
    const ToolEnvironment env = {{{"SUBJECTS_DIR", subjects}, {"SUBJECT", "tiny"}}, {}};
    MNE_COMPARE(run("mne_make_source_space", {"--surf", "white", "--spacing", "0"}, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("--spacing must be a positive number"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(subjects + "/tiny/bem")));
    MNE_COMPARE(run("mne_make_source_space", {"--surf", "white", "--spacing", "33", "--src", subjects}, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Could not open output file"), m_sLastOutput);
    MNE_VERIFY(std::filesystem::is_directory(fsPath(subjects)));
    MNE_COMPARE(run("mne_make_source_space", {"--surf", "white", "--spacing", "33"}, env), 0);
    MNE_COMPARE(run("mne_make_source_space", {"--surf", "white", "--oct", "2"}, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("lh.sphere"), m_sLastOutput);
    MNE_COMPARE(run("mne_make_source_space", {"--surf", "white", "--oct", "2", "--ico", "1"}, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("exactly one"), m_sLastOutput);
    for (const auto& hemi : mne::StringList{"lh", "rh"}) {
        MNE_VERIFY(mne::test::copy_file(dataFile("subjects/from/surf/" + hemi + ".sphere.reg"), subjects + "/tiny/surf/" + hemi + ".sphere"));
    }
    // mne.setup_source_space("tiny", spacing, add_dist=False) on the paired ico-3 spheres
    // and ellipsoid white surfaces. A white-surface nearest neighbour is not a sphere match.
    const std::array<std::array<std::vector<int>, 2>, 2> reference = {{{{{44, 53, 70, 88, 117, 138, 144, 153, 213, 290, 296, 358, 405, 422, 481, 514, 580, 627},
                                                                         {86, 116, 185, 198, 202, 249, 294, 316, 366, 386, 421, 438, 489, 509, 533, 575, 605, 635}}},
                                                                       {{{3, 6, 42, 55, 59, 65, 92, 122, 141, 148, 158, 160, 179, 213, 229, 241, 263, 276, 290, 298, 304, 314, 329, 334, 356, 374, 387, 406, 410, 415, 429, 452, 478, 491, 497, 525, 535, 572, 580, 591, 608, 627},
                                                                         {2, 10, 27, 35, 57, 85, 91, 118, 125, 136, 170, 179, 191, 198, 200, 219, 238, 253, 265, 286, 302, 308, 328, 354, 386, 403, 414, 433, 447, 469, 489, 516, 534, 555, 561, 569, 581, 587, 598, 608, 632, 635}}}}};
    for (std::size_t method = 0; method < reference.size(); ++method) {
        const std::string option = method == 0 ? "oct" : "ico";
        const std::string grade = method == 0 ? "2" : "1";
        MNE_COMPARE(run("mne_make_source_space", {"--surf", "white", "--" + option, grade}, env), 0);
        const auto mapped = mne::SourceSpaces::read(fsPath(subjects + "/tiny/bem/tiny-" + option + "-" + grade + "-src.fif"), false);
        MNE_VERIFY2(mapped && mapped->size() == 2, m_sLastOutput);
        for (int h = 0; h < 2; ++h) {
            const auto& hemisphere = (*mapped)[h];
            const auto& expected = reference[method][static_cast<std::size_t>(h)];
            MNE_COMPARE(hemisphere.coord_frame, FIFFV_COORD_MRI);
            MNE_COMPARE(hemisphere.nuse_tri, method == 0 ? 32 : 80);
            MNE_COMPARE(hemisphere.vertno.size(), expected.size());
            const auto white = mne::FreeSurferSurface::read_geometry(fsPath(subjects + (h == 0 ? "/tiny/surf/lh.white" : "/tiny/surf/rh.white")));
            MNE_VERIFY(white);
            for (std::size_t i = 0; i < expected.size(); ++i) {
                MNE_COMPARE(hemisphere.vertno[i].value(), expected[i]);
                for (int axis = 0; axis < 3; ++axis)
                    MNE_VERIFY(std::abs(hemisphere.rr(expected[i], axis) - 1e-3 * white->rr_mm(expected[i], axis)) < 1e-8);
            }
        }
    }

    // Greedy Euclidean separation >= 33 mm in the original ico-3 vertex order,
    // independently computed in mm on the two translated ellipsoids.
    constexpr std::array selected = {0, 2, 4, 6, 9, 33, 138, 242, 566};
    const auto spaces = mne::SourceSpaces::read(fsPath(subjects + "/tiny/bem/tiny-spacing-33-src.fif"), false);
    MNE_VERIFY2(spaces.has_value(), spaces.error().what());
    MNE_COMPARE(spaces->size(), 2);
    for (int h = 0; h < 2; ++h) {
        const auto& space = (*spaces)[h];
        MNE_COMPARE(space.id, h == 0 ? FIFFV_MNE_SURF_LEFT_HEMI : FIFFV_MNE_SURF_RIGHT_HEMI);
        MNE_COMPARE(space.type, FIFFV_MNE_SPACE_SURFACE);
        MNE_COMPARE(space.coord_frame, FIFFV_COORD_MRI);
        MNE_COMPARE(space.np, 642);
        MNE_COMPARE(space.nuse, selected.size());
        MNE_COMPARE(space.vertno.size(), selected.size());
        for (std::size_t i = 0; i < selected.size(); ++i)
            MNE_COMPARE(space.vertno[i].value(), selected[i]);
        const auto surface = mne::FreeSurferSurface::read_geometry(fsPath(subjects + (h == 0 ? "/tiny/surf/lh.white" : "/tiny/surf/rh.white")));
        MNE_VERIFY(surface && surface->rr_mm.rows() == space.np);
        for (int i = 0; i < space.np; ++i) {
            MNE_COMPARE(space.inuse(i), std::ranges::binary_search(selected, i) ? 1 : 0);
            for (int axis = 0; axis < 3; ++axis)
                MNE_VERIFY(std::abs(space.rr(i, axis) - 1e-3 * surface->rr_mm(i, axis)) < 1e-8);
        }
    }
}

//=============================================================================================================

void TestToolForwardSurface::testSphereArguments()
{
    if (tool("mne_make_sphere_bem").empty())
        MNE_SKIP("mne_make_sphere_bem not built");
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("layers-bem.fif"));
    const mne::StringList args = {"--ico", "0", "--out", out};
    MNE_COMPARE(run("mne_make_sphere_bem", args + mne::StringList{"--origin", "1,2"}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("--origin: need x,y,z"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(out)));
    MNE_COMPARE(run("mne_make_sphere_bem", args + mne::StringList{"--radii", "60,80"}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Number of radii (2) must match number of conductivities (3)"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(out)));
    for (const auto& invalid : std::vector<mne::StringList>{{"--origin", "a,0,0"}, {"--radii", "60,60,90"}, {"--radii", "-1,80,90"}, {"--conductivity", "0.3,nan,0.3"}}) {
        MNE_COMPARE(run("mne_make_sphere_bem", args + invalid), 1);
        MNE_VERIFY(!std::filesystem::exists(fsPath(out)));
    }
    MNE_COMPARE(run("mne_make_sphere_bem", {"--ico", "0", "--out", out + "/blocked.fif"}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("cannot write") && m_sLastOutput.contains("blocked.fif"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(out)));

    MNE_COMPARE(run("mne_make_sphere_bem", args + mne::StringList{"--origin", "10,20,30", "--radii", "90,60,75", "--conductivity", "0.4,0.3,0.005"}), 0);
    auto layers = mne::BEMSurfaceSet::read(fsPath(out));
    MNE_VERIFY(layers && layers->size() == 3);
    const auto volume = mne::utf8_from_path(m_tempDir.file_path("head-src.fif"));
    MNE_COMPARE(run("mne_volume_source_space", {"--bem", out, "--out", volume}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("MRI coordinates"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(volume)));
    constexpr std::array ids = {FIFFV_BEM_SURF_ID_BRAIN, FIFFV_BEM_SURF_ID_SKULL, FIFFV_BEM_SURF_ID_HEAD};
    constexpr std::array sigma = {0.3f, 0.005f, 0.4f};
    for (int i = 0; i < 3; ++i) {
        const auto& layer = (*layers)[i];
        MNE_COMPARE(layer.id, ids[i]);
        MNE_COMPARE(layer.coord_frame, FIFFV_COORD_HEAD);
        MNE_COMPARE(layer.sigma, sigma[i]);
        MNE_COMPARE(layer.np, 12);
        for (int j = 0; j < layer.np; ++j) {
            const double radius = std::hypot(layer.rr(j, 0) - 0.010, layer.rr(j, 1) - 0.020, layer.rr(j, 2) - 0.030);
            MNE_VERIFY(std::abs(radius - (0.060 + i * 0.015)) < 1e-7);
        }
    }
}

//=============================================================================================================

void TestToolForwardSurface::testConstantCollocation()
{
    if (tool("mne_prepare_bem_model").empty())
        MNE_SKIP("mne_prepare_bem_model not built");
    const std::string bem = mne::utf8_from_path(m_tempDir.file_path("single-bem.fif"));
    const std::string sol = mne::utf8_from_path(m_tempDir.file_path("single-bem-sol.fif"));
    MNE_VERIFY(mne::test::copy_file(dataFile("vol_bem.fif"), bem));
    MNE_COMPARE(run("mne_prepare_bem_model", {"--bem", bem, "--method", "cubic"}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Unknown method: cubic"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(sol)));
    const mne::StringList args = {"--bem", bem, "--method", "Constant"};
    MNE_COMPARE(run("mne_prepare_bem_model", args + mne::StringList{"--sol", sol + "/blocked.fif"}), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Cannot write output file") && m_sLastOutput.contains("blocked.fif"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(sol)));
    MNE_COMPARE(run("mne_prepare_bem_model", args), 0);
    auto model = mne::ConductorModel::fwd_bem_load_homog_surface(fsPath(bem));
    MNE_VERIFY(model);
    MNE_COMPARE(model->fwd_bem_load_solution(fsPath(sol), mne::FWD_BEM_CONSTANT_COLL), 1);
    // One unknown per triangle, not per vertex. On a closed homogeneous shell each
    // solid-angle row sums to 2*pi, so the deflated inverse maps ones to ones.
    MNE_COMPARE(model->nsol, 320);
    for (int i = 0; i < model->nsol; ++i) {
        double sum = 0;
        for (int j = 0; j < model->nsol; ++j)
            sum += model->solution(i, j);
        MNE_VERIFY(std::abs(sum - 1.0) < 1e-5);
    }
}

//=============================================================================================================

void TestToolForwardSurface::testFreeSurferLayers()
{
    if (tool("mne_setup_forward_model").empty())
        MNE_SKIP("mne_setup_forward_model not built");
    const std::string subjects = mne::utf8_from_path(m_tempDir.file_path("geometry"));
    const std::string bem = subjects + "/small/bem";
    const std::string model = bem + "/small-320-320-320-bem.fif";
    const mne::StringList args = {"--subjects-dir", subjects, "--subject", "small", "--surf", "--nosol", "--innershift", "1.5", "--skullc", "0.005"};
    MNE_VERIFY(mne::test::make_path(fsPath(bem)));
    const std::string fixtures = dataFile("../../test_mne_flash_bem/data/");
    for (const std::string& name : mne::StringList{"inner_skull.surf", "outer_skull.surf"})
        MNE_VERIFY(mne::test::copy_file(fixtures + name, bem + "/" + name));
    MNE_COMPARE(run("mne_setup_forward_model", args), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Could not find the scalp triangulation"), m_sLastOutput);
    MNE_VERIFY(!std::filesystem::exists(fsPath(model)));
    MNE_VERIFY(mne::test::copy_file(fixtures + "outer_skin.surf", bem + "/outer_skin.surf"));
    MNE_COMPARE(run("mne_setup_forward_model", args), 0);
    const auto layers = mne::BEMSurfaceSet::read(fsPath(model));
    MNE_VERIFY(layers && layers->size() == 3);
    constexpr std::array ids = {FIFFV_BEM_SURF_ID_HEAD, FIFFV_BEM_SURF_ID_SKULL, FIFFV_BEM_SURF_ID_BRAIN};
    // North pole at z = 28 + 0.95 * radius [mm], plus 1.5 mm only for the inner skull.
    constexpr std::array pole = {0.1078, 0.1002, 0.0960};
    for (int i = 0; i < 3; ++i) {
        const auto& layer = (*layers)[i];
        MNE_COMPARE(layer.id, ids[i]);
        MNE_COMPARE(layer.coord_frame, FIFFV_COORD_MRI);
        MNE_COMPARE(layer.sigma, i == 1 ? 0.005f : 0.3f);
        MNE_COMPARE(layer.np, 162);
        MNE_VERIFY(std::abs(layer.rr(0, 0) + 0.00125) < 1e-7);
        MNE_VERIFY(std::abs(layer.rr(0, 1) - 0.0105) < 1e-7);
        MNE_VERIFY(std::abs(layer.rr(0, 2) - pole[i]) < 1e-7);
    }
    MNE_VERIFY(!std::filesystem::exists(fsPath(bem + "/small-320-320-320-bem-sol.fif")));
}

//=============================================================================================================

void TestToolForwardSurface::testMriDestinations()
{
    if (tool("mne_setup_mri").empty())
        MNE_SKIP("mne_setup_mri not built");
    const std::string subjects = mne::utf8_from_path(m_tempDir.file_path("mri-subjects"));
    const std::string mri = subjects + "/small/mri";
    const std::string destination = mri + "/T1-neuromag";
    const std::string cor = destination + "/sets/COR.fif";
    MNE_VERIFY(mne::test::make_path(fsPath(destination)));
    MNE_VERIFY(mne::test::copy_file(dataFile("../../test_mne_setup_mri/data/T1.mgz"), mri + "/T1.mgz"));
    const mne::StringList args = {"--subjects-dir", subjects, "--subject", "small", "--mri", "T1", "--overwrite"};
    for (const std::string& name : mne::StringList{"sets", "slices"}) {
        const std::string blocker = destination + "/" + name;
        MNE_VERIFY(mne::test::write_file(blocker, "existing file"));
        MNE_COMPARE(run("mne_setup_mri", args), 1);
        MNE_VERIFY2(m_sLastOutput.contains("Could not create " + name + " directory"), m_sLastOutput);
        MNE_COMPARE(mne::test::read_file(blocker), std::string("existing file"));
        MNE_VERIFY(std::filesystem::remove(fsPath(blocker)));
        MNE_VERIFY(!std::filesystem::exists(fsPath(cor)));
    }
    MNE_VERIFY(mne::test::make_path(fsPath(cor)));
    MNE_COMPARE(run("mne_setup_mri", args), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Failed to write") && m_sLastOutput.contains("COR.fif"), m_sLastOutput);
    MNE_VERIFY(std::filesystem::is_directory(fsPath(cor)) && std::filesystem::is_empty(fsPath(cor)));
}

//=============================================================================================================

void TestToolForwardSurface::testWatershedDestinations()
{
#ifdef MNE_FREESURFER_STUB
    if (tool("mne_watershed_bem").empty())
        MNE_SKIP("mne_watershed_bem not built");
    const std::string subjects = mne::utf8_from_path(m_tempDir.file_path("watershed"));
    const std::string bem = subjects + "/small/bem";
    const std::string volume = subjects + "/small/mri/T1.mgz";
    FreeSurferStub stub(subjects + "/fs", dataFile("../../test_mne_watershed_bem/data"));
    MNE_VERIFY(stub.install({"mri_watershed"}));
    const auto options = stub.processOptions();
    const ToolEnvironment env = {options.environment, options.removed_environment};
    const mne::StringList args = {"--subjects-dir", subjects, "--subject", "small"};
    MNE_VERIFY(mne::test::make_path(fsPath(subjects + "/small/mri")));
    MNE_VERIFY(mne::test::write_file(volume, "not a gzip-compressed MGH volume"));
    MNE_VERIFY(mne::test::write_file(bem, "existing model"));
    MNE_COMPARE(run("mne_watershed_bem", args, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Could not create the model directory"), m_sLastOutput);
    MNE_COMPARE(mne::test::read_file(bem), std::string("existing model"));
    MNE_VERIFY(std::filesystem::remove(fsPath(bem)));
    MNE_VERIFY(mne::test::make_path(fsPath(bem)));
    MNE_VERIFY(mne::test::write_file(bem + "/watershed", "existing watershed"));
    MNE_COMPARE(run("mne_watershed_bem", args, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Could not create the destination directories"), m_sLastOutput);
    MNE_COMPARE(mne::test::read_file(bem + "/watershed"), std::string("existing watershed"));
    MNE_VERIFY(stub.calls().empty());
    MNE_VERIFY(std::filesystem::remove(fsPath(bem + "/watershed")));
    MNE_COMPARE(run("mne_watershed_bem", args, env), 1);
    MNE_VERIFY2(m_sLastOutput.contains("Failed to read MGH/MGZ file") && m_sLastOutput.contains("T1.mgz"), m_sLastOutput);
    MNE_COMPARE(stub.calls().size(), 1u);
    MNE_VERIFY(!std::filesystem::exists(fsPath(bem + "/small-head.fif")));
#else
    MNE_SKIP("FreeSurfer tools not built");
#endif
}

//=============================================================================================================

void TestToolForwardSurface::testFlashTriangulation()
{
#ifdef MNE_FREESURFER_STUB
    if (tool("mne_flash_bem").empty())
        MNE_SKIP("mne_flash_bem not built");
    const std::string subjects = mne::utf8_from_path(m_tempDir.file_path("flash"));
    const std::string mri = subjects + "/small/mri";
    const std::string fixtures = subjects + "/fixtures";
    MNE_VERIFY(copyTree(dataFile("../../test_mne_flash_bem/data"), fixtures));
    FreeSurferStub stub(subjects + "/fs", fixtures);
    MNE_VERIFY(stub.install({"mri_convert", "mri_make_bem_surfaces"}));
    const auto options = stub.processOptions();
    const ToolEnvironment env = {options.environment, options.removed_environment};
    const mne::StringList args = {"--subjects-dir", subjects, "--subject", "small", "--noconvert"};
    const std::string maps = mri + "/flash/parameter_maps";
    MNE_VERIFY(mne::test::make_path(fsPath(maps)));
    for (const std::string& file : mne::StringList{"flash5.mgz", "flash5_reg.mgz"})
        MNE_VERIFY(mne::test::copy_file(fixtures + "/volume.mgz", maps + "/" + file));
    for (const std::string& set : mne::StringList{"T1", "brain"}) {
        MNE_VERIFY(mne::test::make_path(fsPath(mri + "/" + set)));
        MNE_VERIFY(mne::test::write_file(mri + "/" + set + "/COR-001", "original"));
    }
    // The built-in converter must reject each malformed first shell before publishing any surface.
    const std::pair<std::string, std::string> cases[] = {
        {"0\n", "Invalid vertex count"},
        {"3\n0 0 0\n", "Cannot understand the vertex lines"},
        {"3\n0 0 0\n1 bad 0\n0 1 0\n", "Error reading vertex 1"},
        {"3\n0 0 0\n1 0 0\n0 1 0\n0\n", "Invalid triangle count"},
        {"3\n1 0 0 0\n2 1 0 0\n3 0 1 0\n1\n1 1 2 4\n", "Error reading triangle 0"},
    };
    for (const auto& [tri, message] : cases) {
        stub.clearCalls();
        MNE_VERIFY(mne::test::write_file(fixtures + "/inner_skull.tri", tri));
        MNE_COMPARE(run("mne_flash_bem", args, env), 1);
        MNE_VERIFY2(m_sLastOutput.contains(message) && m_sLastOutput.contains("inner_skull.tri"), m_sLastOutput);
        MNE_COMPARE(stub.calls().size(), 2u);
        MNE_COMPARE(mne::test::read_file(mri + "/brain/COR-001"), std::string("original"));
        for (const std::string& shell : mne::StringList{"inner_skull", "outer_skull", "outer_skin"})
            MNE_VERIFY(!std::filesystem::exists(fsPath(subjects + "/small/bem/flash/" + shell + ".surf")));
    }
#else
    MNE_SKIP("FreeSurfer tools not built");
#endif
}

//=============================================================================================================

void TestToolForwardSurface::compareForward(const std::string& made, const std::string& reference, bool fixed)
{
    auto fwd = mne::Forward::read(fsPath(made));
    MNE_VERIFY2(fwd.has_value(), m_sLastOutput);
    auto ref = mne::Forward::read(fsPath(reference));
    MNE_VERIFY(ref.has_value());
    MNE_COMPARE(fwd->nsource, ref->nsource);
    MNE_COMPARE(fwd->sol.data.rows(), ref->sol.data.rows());
    MNE_VERIFY(fwd->sol.row_names == ref->sol.row_names);

    // MNE-Python's free solution, or its component along the source normals (0, 0, 1) for a fixed one
    Eigen::MatrixXd expected = ref->sol.data;
    if (fixed) {
        expected.resize(ref->sol.data.rows(), ref->nsource);
        for (int k = 0; k < ref->nsource; ++k)
            expected.col(k) = ref->sol.data.col(3 * k + 2);
    }
    // MEG in the sphere is exact (1e-5 of the row maximum); EEG uses fitted Berg dipoles, which MNE-C and MNE-Python
    // fit with different optimisers, so it agrees to 3e-3
    MNE_COMPARE(fwd->sol.data.cols(), expected.cols());
    for (Eigen::Index r = 0; r < expected.rows(); ++r) {
        const std::string& name = ref->sol.row_names[static_cast<std::size_t>(r)];
        const double tolerance = name.starts_with("EEG") ? 3e-3 : 1e-5;
        const double scale = expected.row(r).cwiseAbs().maxCoeff();
        MNE_VERIFY2((fwd->sol.data.row(r) - expected.row(r)).cwiseAbs().maxCoeff() < tolerance * scale, name.c_str());
    }
}

//=============================================================================================================

void TestToolForwardSurface::testForwardSolution()
{
    // MEG and EEG in the sphere model of mne.make_sphere_model(r0=(0, 0, 0.04), head_radius=0.09)
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("sphere-fwd.fif"));
    MNE_COMPARE(run("mne_forward_solution", {"--meg", "--eeg", "--accurate", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans", "--origin", "0:0:40", "--eegrad", "90", "--mindist", "0", "--fwd", out}),
                0);
    compareForward(out, dataFile("fwd_a-fwd.fif"), false);

    // Fixed orientation along the source normals, with the gradient, in MRI coordinates (identical to head here)
    const std::string trans = mne::utf8_from_path(m_tempDir.file_path("identity-trans.txt"));
    MNE_VERIFY(mne::test::write_file(trans, "1 0 0 0\n0 1 0 0\n0 0 1 0\n0 0 0 1\n"));
    const std::string fixed = mne::utf8_from_path(m_tempDir.file_path("sphere-fixed-fwd.fif"));
    MNE_COMPARE(run("mne_forward_solution", {"--meg", "--eeg", "--accurate", "--fixed", "--grad", "--mricoord", "--all", "--includeall", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--trans", trans, "--origin", "0:0:40", "--eegrad", "90", "--fwd", fixed}),
                0);
    compareForward(fixed, dataFile("fwd_a-fwd.fif"), true);
    auto fwd = mne::Forward::read(fsPath(fixed));
    MNE_VERIFY(fwd.has_value());
    MNE_COMPARE(fwd->sol_grad.data.rows(), fwd->sol.data.rows());
    MNE_COMPARE(fwd->sol_grad.data.cols(), 3 * fwd->nsource);
}

//=============================================================================================================

void TestToolForwardSurface::testForwardSolutionOptions()
{
    const mne::StringList base = {"--meg", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--fwd", mne::utf8_from_path(m_tempDir.file_path("opt-fwd.fif"))};
    const std::vector<std::pair<mne::StringList, std::string>> cases = {
        {{"--notrans", "--trans", "other.txt"}, "Choose only one"},
        {{"--notrans", "--origin", "nan:0:40"}, "Could not interpret the origin."},
        {{"--notrans", "--origin", "1:2"}, "Could not interpret the origin."},
        {{"--notrans", "--origin", "a:b:c"}, "Could not interpret the origin."},
        {{"--notrans", "--eeg", "--eegrad", "-5"}, "Radius must be a positive number."},
        {{"--notrans", "--mindist", "abc"}, "Could not interpret the distance."},
    };
    for (const auto& [extra, message] : cases) {
        MNE_VERIFY2(run("mne_forward_solution", base + extra) != 0, mne::join(extra, " "));
        MNE_VERIFY2(m_sLastOutput.contains(message), m_sLastOutput);
    }

    // Options that reach the computation, which then fails on the missing inputs they name
    const mne::StringList failing[] = {
        {"--mri", mne::utf8_from_path(m_tempDir.file_path("missing-trans.fif")), "--origin", "0:0:40"},
        {"--trans", mne::utf8_from_path(m_tempDir.file_path("missing-trans.txt")), "--origin", "0:0:40"},
        {"--notrans", "--bem", mne::utf8_from_path(m_tempDir.file_path("missing-bem.fif")), "--mindist", "-1", "--mindistout", mne::utf8_from_path(m_tempDir.file_path("omit.txt"))},
        {"--notrans", "--eeg", "--eegscalp", "--eegmodels", mne::utf8_from_path(m_tempDir.file_path("missing-models.txt")), "--eegmodel", "Nope", "--origin", "0:0:40"},
        {"--notrans", "--origin", "0:0:40", "--label", mne::utf8_from_path(m_tempDir.file_path("missing-lh.label"))},
    };
    for (const mne::StringList& extra : failing)
        MNE_VERIFY2(run("mne_forward_solution", base + extra) != 0, (mne::join(extra, " ") + ": " + m_sLastOutput));

    // Settings that fail the integrity check: no output file
    MNE_VERIFY(run("mne_forward_solution", {"--meg", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans"}) != 0);

    // An output that cannot be written
    MNE_VERIFY(run("mne_forward_solution", {"--meg", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans", "--origin", "0:0:40", "--fwd", mne::utf8_from_path(m_tempDir.file_path("no/dir/x-fwd.fif"))}) != 0);
}

//=============================================================================================================

void TestToolForwardSurface::testAverageForward()
{
    // Weights 1 and 3 are normalised to 0.25 and 0.75, as in mne.average_forward_solutions
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("avg-fwd.fif"));
    MNE_COMPARE(run("mne_average_forward_solutions", {"--fwd", dataFile("fwd_a-fwd.fif"), "--fwd", dataFile("fwd_b-fwd.fif"), "--weights", "1,3", "--out", out}), 0);
    compareForward(out, dataFile("avg-fwd.fif"), false);

    // The same from a list file with a comment and a blank line
    const std::string list = mne::utf8_from_path(m_tempDir.file_path("fwds.txt"));
    MNE_VERIFY(mne::test::write_file(list, "# forward solutions\n" + dataFile("fwd_a-fwd.fif") + "\n\n  " + dataFile("fwd_b-fwd.fif") + "\n"));
    const std::string outList = mne::utf8_from_path(m_tempDir.file_path("avg-list-fwd.fif"));
    MNE_COMPARE(run("mne_average_forward_solutions", {"--listfile", list, "--weights", "1,3", "--out", outList}), 0);
    compareForward(outList, dataFile("avg-fwd.fif"), false);

    // Equal weights: the plain mean
    const std::string outEqual = mne::utf8_from_path(m_tempDir.file_path("avg-equal-fwd.fif"));
    MNE_COMPARE(run("mne_average_forward_solutions", {"--fwd", dataFile("fwd_a-fwd.fif"), "--fwd", dataFile("fwd_a-fwd.fif"), "--out", outEqual}), 0);
    compareForward(outEqual, dataFile("fwd_a-fwd.fif"), false);

    // Gradients must be averaged with the lead field, never copied from the first input.
    const std::string first = mne::utf8_from_path(m_tempDir.file_path("first-grad-fwd.fif"));
    const std::string second = mne::utf8_from_path(m_tempDir.file_path("second-grad-fwd.fif"));
    const std::string combined = mne::utf8_from_path(m_tempDir.file_path("avg-grad-fwd.fif"));
    const mne::StringList gradArgs = {"--meg", "--fixed", "--grad", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans"};
    MNE_COMPARE(run("mne_forward_solution", gradArgs + mne::StringList{"--origin", "0:0:40", "--fwd", first}), 0);
    MNE_COMPARE(run("mne_forward_solution", gradArgs + mne::StringList{"--origin", "5:0:40", "--fwd", second}), 0);
    MNE_COMPARE(run("mne_average_forward_solutions", {"--fwd", first, "--fwd", second, "--weights", "1,3", "--out", combined}), 0);
    const auto gradA = mne::Forward::read(fsPath(first));
    const auto gradB = mne::Forward::read(fsPath(second));
    const auto gradMean = mne::Forward::read(fsPath(combined));
    MNE_VERIFY(gradA && gradB && gradMean);
    MNE_VERIFY(!gradA->sol_grad.empty());
    MNE_VERIFY(!gradA->sol_grad.data.isApprox(gradB->sol_grad.data, 1e-5));
    MNE_VERIFY(gradMean->sol_grad.data.isApprox(0.25 * gradA->sol_grad.data + 0.75 * gradB->sol_grad.data, 1e-7));

    // A fixed-orientation solution has other dimensions
    const std::string fixed = mne::utf8_from_path(m_tempDir.file_path("avg-fixed-fwd.fif"));
    MNE_COMPARE(run("mne_forward_solution", {"--meg", "--eeg", "--accurate", "--fixed", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans", "--origin", "0:0:40", "--fwd", fixed}),
                0);

    const std::string a = dataFile("fwd_a-fwd.fif");
    const std::vector<std::pair<mne::StringList, std::string>> cases = {
        {{"--fwd", a, "--out", out}, "At least 2 forward solutions are required."},
        {{"--fwd", a, "--fwd", a}, "--out is required."},
        {{"--fwd", a, "--fwd", a, "--weights", "0,0", "--out", out}, "finite positive sum"},
        {{"--fwd", a, "--fwd", a, "--weights", "1,-1", "--out", out}, "finite and nonnegative"},
        {{"--fwd", a, "--fwd", a, "--weights", "1,bad", "--out", out}, "finite and nonnegative"},
        {{"--fwd", a, "--fwd", a, "--weights", "1,nan", "--out", out}, "finite and nonnegative"},
        {{"--fwd", a, "--fwd", a, "--weights", "1,2,3", "--out", out}, "doesn't match number of files"},
        {{"--listfile", mne::utf8_from_path(m_tempDir.file_path("missing.txt")), "--out", out}, "Cannot open list file"},
        {{"--fwd", mne::utf8_from_path(m_tempDir.file_path("missing-fwd.fif")), "--fwd", a, "--out", out}, ""},
        {{"--fwd", a, "--fwd", mne::utf8_from_path(m_tempDir.file_path("missing-fwd.fif")), "--out", out}, ""},
        {{"--fwd", a, "--fwd", fixed, "--out", out}, "dimension mismatch"},
        {{"--fwd", a, "--fwd", a, "--out", mne::utf8_from_path(m_tempDir.file_path("no/dir/x-fwd.fif"))}, ""},
    };
    for (const auto& [args, message] : cases) {
        MNE_VERIFY2(run("mne_average_forward_solutions", args) != 0, mne::join(args, " "));
        MNE_VERIFY2(m_sLastOutput.contains(message), m_sLastOutput);
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestToolForwardSurface, MNE_TEST(testFitSphere), MNE_TEST(testFitSphereErrors), MNE_TEST(testMakeMorphMaps), MNE_TEST(testMorphLabels), MNE_TEST(testVolumeSourceSpace), MNE_TEST(testVolumeWriteFailures), MNE_TEST(testEegLayout), MNE_TEST(testAnnotationLabels), MNE_TEST(testSurfaceSpacing), MNE_TEST(testSphereArguments), MNE_TEST(testConstantCollocation), MNE_TEST(testFreeSurferLayers), MNE_TEST(testMriDestinations), MNE_TEST(testWatershedDestinations), MNE_TEST(testFlashTriangulation), MNE_TEST(testForwardSolution), MNE_TEST(testForwardSolutionOptions), MNE_TEST(testAverageForward))
