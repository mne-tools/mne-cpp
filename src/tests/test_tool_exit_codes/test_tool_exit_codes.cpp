//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_exit_codes.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     July, 2026
 * @brief    Assert the command-line contract of every tool in src/tools.
 *
 * A tool that prints an error and then exits zero is worse than one that says
 * nothing at all: every script built on it treats the run as a success. The
 * contract table below has one row per command-line tool. Each row states
 * which of five checks apply, and gives a reason where one cannot:
 *
 * - --help exits 0 and its output names the tool,
 * - --version reports MNE_CPP_VERSION,
 * - an unknown option exits non-zero with a diagnostic on stderr,
 * - a missing required input exits non-zero with a diagnostic on stderr,
 * - a nonexistent input file exits non-zero (without crashing) with a diagnostic.
 *
 * everyToolHasContractRow() enumerates the executables under src/tools, so a new
 * tool without a row fails the test. A few representative successful file
 * operations are exercised as well.
 *
 * Check the exit status and the presence of a diagnostic, not its wording.
 * When a command lacks just one required option, check that the diagnostic
 * names that option rather than reporting an unrelated file error. Rejected
 * operations must preserve their input and leave no partial output.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <system_error>
#include <vector>
#include <string>
#include <string_view>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

namespace
{

/** Whether a file may be run, as QFileInfo::isExecutable(). */
bool isExecutable(const std::filesystem::path& path)
{
#ifdef _WIN32
    static_cast<void>(path);
    return true;
#else
    std::error_code error;
    const std::filesystem::perms permissions = std::filesystem::status(path, error).permissions();
    return (permissions & (std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec)) !=
        std::filesystem::perms::none;
#endif
}

/** The arguments of @p a followed by those of @p b, as QStringList::operator+(). */
mne::StringList operator+(mne::StringList a, const mne::StringList& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

/** The checks of the command-line contract. */
enum class Check
{
    Help,
    Version,
    UnknownOption,
    MissingInput,
    NonexistentInput
};

/**
 * One row of the contract table: a tool, the arguments of its input checks and the checks that do not apply.
 *
 * In arguments, __MISSING__ stands for an input file that does not exist and __MISSING_OUT__ for an output path
 * inside the same scratch directory.
 */
struct ToolContract
{
    std::string sourceDir;                      /**< Directory of the executable's CMakeLists.txt, relative to src/. */
    mne::StringList nonexistentInput;           /**< Arguments that name a nonexistent input file. */
    mne::StringList missingInput;               /**< Arguments that omit a required input; empty runs the bare tool. */
    std::map<Check, std::string> notApplicable; /**< Checks the tool cannot satisfy, with the reason. */

    /** The executable name, the last component of the source directory. */
    std::string name() const
    {
        return sourceDir.substr(sourceDir.rfind('/') + 1);
    }

    /** This row with @p check marked as not applicable for @p reason. */
    ToolContract without(Check check, const std::string& reason) const
    {
        ToolContract row = *this;
        row.notApplicable.insert_or_assign(check, reason);
        return row;
    }

    /** This row with @p arguments as the missing-input case instead of running the bare tool. */
    ToolContract missing(const mne::StringList& arguments) const
    {
        ToolContract row = *this;
        row.missingInput = arguments;
        return row;
    }
};

ToolContract tool(const std::string& sourceDir, const mne::StringList& nonexistentInput)
{
    return ToolContract{sourceDir, nonexistentInput, {}, {}};
}

// Placeholders for a missing input and output path
// NOLINTNEXTLINE(bugprone-throwing-static-initialization): QStringLiteral data is static and does not allocate
const std::string M = std::string("__MISSING__");
// NOLINTNEXTLINE(bugprone-throwing-static-initialization): QStringLiteral data is static and does not allocate
const std::string O = std::string("__MISSING_OUT__");

/** The contract table: one row per executable in src/tools, plus command-line tools that live elsewhere. */
const std::vector<ToolContract>& contractTable()
{
    static const std::vector<ToolContract> table = {
        // Acquisition
        tool("tools/acquisition/mne_acq", {"info", "fiff://" + M}),
        tool("tools/acquisition/mne_acq_bench", {})
            .without(Check::MissingInput, "a benchmark: without arguments it runs its full suite on synthetic data")
            .without(Check::NonexistentInput, "reads no input file; --json names an output"),

        // Conversion
        tool("tools/conversion/mne_brain_vision2fiff", {"--vhdr", M, "--out", O}),
        tool("tools/conversion/mne_convert_ctf_markers", {"--markers", M, "--sfreq", "1000", "--out", O}),
        tool("tools/conversion/mne_convert_dig_data", {"--fif", M, "--hptsout", O}),
        // An unreadable --meas used to escape as an uncaught mne::Error and abort the tool
        tool("tools/conversion/mne_convert_lspcov", {"--lspcov", M, "--meas", M, "--outasc", O}),
        tool("tools/conversion/mne_convert_ncov", {"--ncov", M, "--meas", M, "--cov", O}),
        tool("tools/conversion/mne_convert_surface", {"--surf", M, "--out", O}),
        tool("tools/conversion/mne_ctf2fiff", {"--ds", M, "--out", O}),
        tool("tools/conversion/mne_ctf_dig2fiff", {"--ctf", M, "--fif", O}),
        tool("tools/conversion/mne_edf2fiff", {"--fileIn", M + ".edf", "--fileOut", O}),
        tool("tools/conversion/mne_epochs2mat",
             {"--raw", M, "--event", M, "--tmin", "-0.1", "--tmax", "0.2", "--event-id", "1", "--out", O}),
        tool("tools/conversion/mne_eximia2fiff", {"--nxe", M, "--out", O}),
        tool("tools/conversion/mne_kit2fiff", {"--sqd", M, "--out", O}),
        tool("tools/conversion/mne_make_cor_set", {"--mgh", M, "--out", O}),
        tool("tools/conversion/mne_mna_bids_converter", {"convert", M + ".mna", O}),
        tool("tools/conversion/mne_raw2mat", {"--raw", M, "--out", O}),
        tool("tools/conversion/mne_raw_to_bids", {"--raw", M, "--bids-root", O, "--subject", "01", "--task", "x"}),
        tool("tools/conversion/mne_tufts2fiff", {"--raw", M, "--out", O}),

        // Forward modeling
        tool("tools/forward/mne_average_forward_solutions", {"--fwd", M, "--fwd", M, "--out", O}),
        tool("tools/forward/mne_check_surface", {"--bem", M}),
        tool("tools/forward/mne_fit_sphere_to_surf", {"--surf", M, "--out", O}),
        tool("tools/forward/mne_flash_bem", {"--subject", "sample", "--subjects-dir", M, "--noconvert"}),
        tool("tools/forward/mne_forward_solution",
             {"--src", M, "--meas", M, "--bem", M, "--mri", M, "--fwd", O, "--meg"}),
        tool("tools/forward/mne_make_scalp_surfaces", {"--bem", M, "--out", O}),
        tool("tools/forward/mne_make_source_space",
             {"--subject", "sample", "--subjects_dir", M, "--surf", "white", "--ico", "4", "--src", O}),
        tool("tools/forward/mne_make_sphere_bem", {})
            .without(Check::NonexistentInput, "builds the sphere model from numeric options and reads no input file"),
        tool("tools/forward/mne_prepare_bem_model", {"--bem", M, "--sol", O}),
        tool("tools/forward/mne_setup_forward_model", {"--subject", "sample", "--subjects-dir", M}),
        tool("tools/forward/mne_setup_mri", {"--subject", "sample", "--subjects-dir", M}),
        tool("tools/forward/mne_surf2bem", {"--surf", M, "--id", "4", "--fif", O}),
        tool("tools/forward/mne_transform_points", {"--trans", M, "--in", M, "--out", O, "--from", "head", "--to", "mri"}),
        tool("tools/forward/mne_watershed_bem", {"--subject", "sample", "--subjects-dir", M}),

        // Information and inspection
        tool("tools/info/mne_check_eeg_locations", {"--meas", M}),
        tool("tools/info/mne_collect_transforms", {"--meas", M}),
        tool("tools/info/mne_compare_fif_files", {"--file1", M, "--file2", M}),
        tool("tools/info/mne_evoked_data_summary", {"--meas", M}),
        tool("tools/info/mne_list_bem", {"--bem", M, "--out", O}),
        tool("tools/info/mne_list_coil_def", {"--coildef", M})
            .without(Check::MissingInput, "--coildef is optional; without it the bundled coil definitions are listed"),
        tool("tools/info/mne_list_proj", {"--meas", M}),
        tool("tools/info/mne_list_source_space", {"--src", M}),
        tool("tools/info/mne_sensor_locations", {"--meas", M, "--out", O}),
        tool("tools/info/mne_show_fiff", {"--in", M}),
        tool("tools/info/mne_show_mna", {M + ".mna"}),

        // Inverse modeling
        tool("tools/inverse/mne_average_estimates", {"--desc", M, "--out", O}),
        tool("tools/inverse/mne_compute_cmne", {"--fwd", M, "--cov", M, "--evoked", M, "--out", O}),
        tool("tools/inverse/mne_compute_mne", {"--inv", M, "--meas", M}),
        tool("tools/inverse/mne_compute_raw_inverse", {"--in", M, "--inv", M}),
        tool("tools/inverse/mne_dipole_fit", {"--meas", M, "--dip", O, "--meg"}),
        tool("tools/inverse/mne_inverse_operator", {"--fwd", M, "--noisecov", M, "--meg", "--inv", O}),
        tool("tools/inverse/mne_inverse_pipeline", {"--project", M + ".mna"}),
        tool("tools/inverse/mne_label_ssp", {"--fwd", M, "--label", M, "--out", O}),
        tool("tools/inverse/mne_make_movie", {"--stcin", M, "--subject", "sample", "--subjects-dir", M}),
        tool("tools/inverse/mne_make_uniform_stc", {"--src", M, "--out", O}),
        tool("tools/inverse/mne_map_data", {"--from", M, "--to", M, "--fwd", M, "--out", O}),
        tool("tools/inverse/mne_process_stc", {"--in", M, "--out", O}),
        tool("tools/inverse/mne_sensitivity_map", {"--fwd", M, "--out", O}),
        tool("tools/inverse/mne_smooth", {"--src", M, "--stc", M, "--out", O}),
        tool("tools/inverse/mne_volume_data2mri", {"--src", M, "--stc", M, "--out", O}),

        // Preprocessing
        tool("tools/preprocessing/mne_add_to_meas_info", {"--add", M, "--dest", O}),
        tool("tools/preprocessing/mne_add_triggers", {"--raw", M, "--trg", M, "--out", O}),
        tool("tools/preprocessing/mne_anonymize", {"--in", M}),
        tool("tools/preprocessing/mne_change_baselines", {"--meas", M, "--bmin", "-0.1", "--bmax", "0", "--out", O}),
        tool("tools/preprocessing/mne_change_nave", {"--meas", M, "--nave", "1", "--out", O}),
        tool("tools/preprocessing/mne_compensate_data", {"--in", M, "--out", O, "--grade", "0"}),
        tool("tools/preprocessing/mne_copy_processing_history", {"--from", M, "--to", O}),
        tool("tools/preprocessing/mne_cov2proj", {"--cov", M, "--out", O}),
        tool("tools/preprocessing/mne_create_comp_data", {"--in", M, "--kind", "101", "--out", O}),
        tool("tools/preprocessing/mne_dacq_annotator", {"--meas", M, "--list"}),
        // mne_fix_mag_coil_types used to report every file as failed and still exit zero
        tool("tools/preprocessing/mne_fix_mag_coil_types", {M}),
        tool("tools/preprocessing/mne_fix_stim14", {M}),
        tool("tools/preprocessing/mne_insert_4D_comp", {"--in", M, "--ref", M, "--out", O}),
        tool("tools/preprocessing/mne_make_derivations", {"--in", M, "--out", O}),
        tool("tools/preprocessing/mne_mark_bad_channels", {"--fif", M, "--bad", M}),
        tool("tools/preprocessing/mne_process_raw", {"--raw", M, "--save", O}),
        tool("tools/preprocessing/mne_rename_channels", {"--fif", M, "--alias", M}),
        tool("tools/preprocessing/mne_toggle_skips", {"--raw", M}),

        // Installation
        tool("tools/installation/mne_launcher", {})
            .without(Check::NonexistentInput, "its input is a manifest URL; one that cannot be read ends with exit code 7 (test_mne_launcher)"),

        // Server
        tool("tools/server/mne_mcp", {})
            .without(Check::MissingInput, "an MCP server: without arguments it serves its standard input until that closes")
            .without(Check::NonexistentInput, "reads no input file: it finds the applications through their instance files"),
        tool("tools/server/mne_rt_server/mne_rt_server", {})
            .without(Check::MissingInput, "a server: without arguments it serves the default recording until stopped")
            .without(Check::NonexistentInput, "a server: an unreadable --file falls back to the default recording"),

        // Simulation
        tool("tools/simulation/mne_simu", {"--fwd", M, "--raw", M, "--out", O}),

        // Surface
        tool("tools/surface/mne_add_patch_info", {"--src", M, "--out", O}),
        tool("tools/surface/mne_annot2labels", {"--subject", "sample", "--subjects_dir", M, "--annot", "aparc", "--outdir", O}),
        tool("tools/surface/mne_make_eeg_layout", {"--fif", M, "--out", O}),
        tool("tools/surface/mne_make_morph_maps", {"--from", "sample", "--to", "sample", "--subjects_dir", M, "--out", O}),
        tool("tools/surface/mne_morph_labels",
             {"--from", "sample", "--to", "sample", "--subjects_dir", M, "--hemi", "lh", "--label", M, "--out", O}),
        tool("tools/surface/mne_volume_source_space", {"--bem", M, "--out", O}),

        // Visualization
        tool("tools/visualization/mne_render", {"--raw", M, "--out", O + ".png"}),
        tool("tools/visualization/mne_screenshot_regression", {"--subjects-dir", M, "--out", O + ".png"}),
    };
    return table;
}

/** The outcome of one tool run. */
struct ToolRun
{
    bool started = false;  /**< Whether the process could be started. */
    bool finished = false; /**< Whether it finished before the timeout. */
    bool crashed = false;  /**< Whether it ended through a signal or an uncaught exception. */
    int exitCode = -1;     /**< Exit status of a normal exit. */
    std::string stdOut;    /**< Everything written to stdout. */
    std::string stdErr;    /**< Everything written to stderr. */

    /** Whether the tool ended normally with a non-zero status. */
    bool failedCleanly() const
    {
        return started && finished && !crashed && exitCode != 0;
    }

    /** A short description of the outcome for failure messages. */
    std::string describe() const
    {
        if (!started)
            return std::string("could not be started");
        if (!finished)
            return std::string("did not finish in time");
        if (crashed)
            return std::string("crashed; stderr: ") + std::string(mne::trimmed(stdErr).substr(0, 300));
        return std::format("exited {}; stderr: ", exitCode) + std::string(mne::trimmed(stdErr).substr(0, 300));
    }
};

/** The tool of a data row as resolved for one check. */
struct ContractTool
{
    std::string path;    /**< The executable, empty when the check is skipped or failed. */
    std::string skip;    /**< Why the check is skipped, empty otherwise. */
    std::string failure; /**< Why the check fails before running the tool, empty otherwise. */
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestToolExitCodes
 *
 * @brief The TestToolExitCodes class checks the command-line contract of every tool.
 *
 */
class TestToolExitCodes
{
public:
    TestToolExitCodes();

public:
    void initTestCase();
    void everyToolHasContractRow();
    void helpNamesTool_data();
    void helpNamesTool();
    void versionReportsRelease_data();
    void versionReportsRelease();
    void unknownOptionFails_data();
    void unknownOptionFails();
    void missingRequiredInputFails_data();
    void missingRequiredInputFails();
    void missingOptionReportedBeforeFileAccess_data();
    void missingOptionReportedBeforeFileAccess();
    void nonexistentInputFileFails_data();
    void nonexistentInputFileFails();
    void rejectedFileOperations_data();
    void rejectedFileOperations();
    void invalidListSourceSpaceInputs();
    void invalidCmneModes();
    void projectorJsonDistinguishesEmptyFromError();
    void bundledCoilGeometry();
    void changeEvokedCount();
    void volumeTransformChain();
    void transformPointsJson();
    void validFiffFileOperations();

private:
    /** Locate a tool next to the test binary, or an empty string when it was not built. */
    std::string findTool(const std::string& name) const;

    /** Give the child process a chance of finding the Qt and MNE-CPP libraries, and a deterministic environment. */
    mne::ProcessOptions processOptions() const;

    /** Run a tool and capture its exit status and output. */
    ToolRun runToolCaptured(const std::string& path, const mne::StringList& arguments) const;

    /** Run a tool and return its exit code, or -1 when it could not be run at all. */
    int runTool(const std::string& path, const mne::StringList& arguments) const;

    /** Delete anything a previous case left behind at the missing-input paths. */
    void clearMissingPaths() const;

    /** Add one data row per table row for @p check. */
    void addContractRows(Check check) const;

    /** Resolve the tool of the current data row: its path, why the check is skipped, or why the test fails. */
    ContractTool resolveContractTool() const;

    mne::TemporaryDirectory m_tempDir;
    std::string m_sMissingFile;
    std::string m_sMissingOutFile;
    std::string m_sWorkDir;
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TestToolExitCodes::TestToolExitCodes()
{
}

//=============================================================================================================

void TestToolExitCodes::initTestCase()
{
    // Scoped to a directory that is created and removed per run. Some tools open
    // their input read-write and so leave an empty file behind on failure, which
    // would make a fixed path in the system temp directory exist on the second
    // run and quietly turn these into different tests.
    MNE_VERIFY(m_tempDir.is_valid());
    m_sMissingFile = mne::utf8_from_path(m_tempDir.file_path("no_such_file.fif"));
    m_sMissingOutFile = mne::utf8_from_path(m_tempDir.file_path("no_such_output.fif"));
    // Tools that write next to the current directory do so here, not in the build tree
    m_sWorkDir = mne::utf8_from_path(m_tempDir.file_path("work"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(m_sWorkDir)));
}

//=============================================================================================================

void TestToolExitCodes::clearMissingPaths() const
{
    for (const std::string& path : {m_sMissingFile, m_sMissingOutFile}) {
        std::filesystem::remove(mne::path_from_utf8(path));
        std::error_code error;
        std::filesystem::remove_all(mne::path_from_utf8(path), error);
    }
}

//=============================================================================================================

std::string TestToolExitCodes::findTool(const std::string& name) const
{
    const std::string appDir = mne::utf8_from_path(mne::executable_dir());

#ifdef _WIN32
    const std::string suffix = ".exe";
#else
    const std::string suffix = std::string();
#endif

    const mne::StringList candidates = {
        appDir + "/" + name + suffix,
        appDir + "/../apps/" + name + suffix,
        appDir + "/../bin/" + name + suffix,
        // Tools with a GUI mode are macOS app bundles when BUILD_MAC_APP_BUNDLE is on.
        appDir + "/../bin/" + name + ".app/Contents/MacOS/" + name};

    for (const std::string& path : candidates) {
        std::error_code error;
        if (std::filesystem::is_regular_file(mne::path_from_utf8(path), error) && isExecutable(mne::path_from_utf8(path))) {
            return mne::utf8_from_path(std::filesystem::canonical(mne::path_from_utf8(path), error));
        }
    }

    return std::string();
}

//=============================================================================================================

mne::ProcessOptions TestToolExitCodes::processOptions() const
{
    mne::ProcessOptions options;

    // The Windows loader does not resolve ".." inside PATH entries, so these
    // have to be cleaned into absolute paths before they are of any use.
    const std::string qtBinDir = mne::utf8_from_path((mne::executable_dir() / "../../../src/3rdparty/qt/dynamic/bin").lexically_normal());
    const std::string appDir = mne::utf8_from_path(mne::executable_dir().lexically_normal());

#ifdef _WIN32
    const char separator = ';';
#else
    const char separator = ':';
#endif

    const char* path = std::getenv("PATH");
    options.environment = {{"PATH", appDir + separator + qtBinDir + separator + (path != nullptr ? path : "")},
                           {"QT_QPA_PLATFORM", "offscreen"},
                           {"FREESURFER_HOME", mne::utf8_from_path(m_tempDir.file_path("no_freesurfer_home"))}};

    // The FreeSurfer tools fall back to these variables; a developer's own
    // setup must not decide which input the contract checks see.
    options.removed_environment = {"SUBJECTS_DIR", "SUBJECT"};

    options.working_dir = mne::path_from_utf8(m_sWorkDir);
    // A tool that asks for confirmation must not wait for the test: its standard input is empty
    options.timeout = std::chrono::milliseconds(120000);
    return options;
}

//=============================================================================================================

ToolRun TestToolExitCodes::runToolCaptured(const std::string& path, const mne::StringList& arguments) const
{
    ToolRun run;
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(path), arguments, processOptions());

    run.started = proc.started;
    if (!run.started) {
        return run;
    }
    run.finished = !proc.timed_out;
    if (!run.finished) {
        return run;
    }
    run.crashed = proc.crashed;
    run.exitCode = run.crashed ? -1 : proc.exit_code;
    run.stdOut = proc.std_out;
    run.stdErr = proc.std_err;
    return run;
}

//=============================================================================================================

int TestToolExitCodes::runTool(const std::string& path, const mne::StringList& arguments) const
{
    const ToolRun run = runToolCaptured(path, arguments);
    return run.started && run.finished && !run.crashed ? run.exitCode : -1;
}

//=============================================================================================================

void TestToolExitCodes::addContractRows(Check check) const
{
    mne::test::add_column<std::string>("tool");
    mne::test::add_column<mne::StringList>("arguments");
    mne::test::add_column<std::string>("notApplicable");

    for (const ToolContract& row : contractTable()) {
        mne::StringList arguments;
        switch (check) {
            case Check::Help:
                arguments = {"--help"};
                break;
            case Check::Version:
                arguments = {"--version"};
                break;
            case Check::UnknownOption:
                arguments = {"--no-such-option-for-the-contract-test"};
                break;
            case Check::MissingInput:
                arguments = row.missingInput;
                break;
            case Check::NonexistentInput:
                arguments = row.nonexistentInput;
                break;
        }
        mne::test::new_row(row.name().c_str()) << row.name() << arguments << (row.notApplicable.contains(check) ? row.notApplicable.at(check) : std::string());
    }
}

//=============================================================================================================

ContractTool TestToolExitCodes::resolveContractTool() const
{
    MNE_FETCH(std::string, tool);
    MNE_FETCH(std::string, notApplicable);

    ContractTool resolved;
    if (!notApplicable.empty()) {
        resolved.skip = "not applicable: " + notApplicable;
        return resolved;
    }

    resolved.path = findTool(tool);
    if (resolved.path.empty()) {
        // Only a tool switched off in this configuration may be absent
        const mne::StringList built = mne::split(std::string(BUILT_CLI_TOOLS), ',', true);
        if (std::ranges::find(built, tool) != built.end()) {
            resolved.failure = tool + " is a target of this build but its executable was not found";
        } else {
            resolved.skip = tool + " is disabled in this build configuration";
        }
    }
    return resolved;
}

//=============================================================================================================

void TestToolExitCodes::everyToolHasContractRow()
{
    const std::filesystem::path sourceRoot = mne::path_from_utf8(MNE_CPP_SOURCE_DIR).lexically_normal();
    MNE_VERIFY2(std::filesystem::exists(sourceRoot / "tools"), ("no src/tools below " + mne::utf8_from_path(sourceRoot)));

    // A tool is a directory below src/tools whose CMakeLists.txt adds an executable
    static const std::regex executable(R"((^|\n)\s*(qt_)?add_executable\s*\()");
    std::set<std::string> toolDirs;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(sourceRoot / "tools")) {
        if (!entry.is_regular_file() || entry.path().filename() != "CMakeLists.txt") {
            continue;
        }
        const std::optional<std::string> text = mne::test::read_file(mne::utf8_from_path(entry.path()));
        MNE_VERIFY(text.has_value());
        if (std::regex_search(*text, executable)) {
            const std::u8string relative = entry.path().parent_path().lexically_relative(sourceRoot).generic_u8string();
            toolDirs.insert(std::string(relative.begin(), relative.end()));
        }
    }
    MNE_VERIFY2(!toolDirs.empty(), "no executables found below src/tools");

    std::set<std::string> rowDirs;
    std::set<std::string> rowNames;
    for (const ToolContract& row : contractTable()) {
        MNE_VERIFY2(!rowDirs.contains(row.sourceDir), ("duplicate contract row: " + row.sourceDir));
        MNE_VERIFY2(!rowNames.contains(row.name()), ("duplicate tool name: " + row.name()));
        rowDirs.insert(row.sourceDir);
        rowNames.insert(row.name());
        for (const auto& [check, reason] : row.notApplicable) {
            MNE_VERIFY2(!std::string(mne::trimmed(reason)).empty(), (row.name() + " skips a check without a reason"));
        }
        if (!row.sourceDir.starts_with("tools/")) {
            MNE_VERIFY2(std::filesystem::exists(sourceRoot / mne::path_from_utf8(row.sourceDir)), ("contract row for a missing directory: " + row.sourceDir));
        }
    }

    mne::StringList withoutRow;
    std::ranges::set_difference(toolDirs, rowDirs, std::back_inserter(withoutRow));
    MNE_VERIFY2(withoutRow.empty(),
                ("tools without a row in the contract table: " + mne::join(withoutRow, ", ")));

    mne::StringList stale;
    for (const std::string& dir : rowDirs) {
        if (dir.starts_with("tools/") && !toolDirs.contains(dir)) {
            stale.push_back(dir);
        }
    }
    std::ranges::sort(stale);
    MNE_VERIFY2(stale.empty(), ("contract rows without a tool in src/tools: " + mne::join(stale, ", ")));
}

//=============================================================================================================

void TestToolExitCodes::helpNamesTool_data()
{
    addContractRows(Check::Help);
}

//=============================================================================================================

void TestToolExitCodes::helpNamesTool()
{
    const ContractTool resolved = resolveContractTool();
    if (!resolved.skip.empty()) {
        MNE_SKIP(resolved.skip);
    }
    MNE_VERIFY2(!resolved.path.empty(), resolved.failure);
    const std::string& path = resolved.path;
    MNE_FETCH(std::string, tool);
    MNE_FETCH(mne::StringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    MNE_VERIFY2(run.started && run.finished && !run.crashed, (tool + " --help " + run.describe()));
    MNE_VERIFY2(run.exitCode == 0, (tool + " --help " + run.describe()));
    MNE_VERIFY2((run.stdOut + run.stdErr).contains(tool), (tool + " --help does not name the tool"));
}

//=============================================================================================================

void TestToolExitCodes::versionReportsRelease_data()
{
    addContractRows(Check::Version);
}

//=============================================================================================================

void TestToolExitCodes::versionReportsRelease()
{
    const ContractTool resolved = resolveContractTool();
    if (!resolved.skip.empty()) {
        MNE_SKIP(resolved.skip);
    }
    MNE_VERIFY2(!resolved.path.empty(), resolved.failure);
    const std::string& path = resolved.path;
    MNE_FETCH(std::string, tool);
    MNE_FETCH(mne::StringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    MNE_VERIFY2(run.started && run.finished && !run.crashed, (tool + " --version " + run.describe()));
    MNE_VERIFY2(run.exitCode == 0, (tool + " --version " + run.describe()));
    MNE_VERIFY2((run.stdOut + run.stdErr).contains(std::string(MNE_CPP_VERSION)),
                (tool + " --version does not report " MNE_CPP_VERSION ": " + std::string(mne::trimmed(run.stdOut).substr(0, 200))));
}

//=============================================================================================================

void TestToolExitCodes::unknownOptionFails_data()
{
    addContractRows(Check::UnknownOption);
}

//=============================================================================================================

void TestToolExitCodes::unknownOptionFails()
{
    const ContractTool resolved = resolveContractTool();
    if (!resolved.skip.empty()) {
        MNE_SKIP(resolved.skip);
    }
    MNE_VERIFY2(!resolved.path.empty(), resolved.failure);
    const std::string& path = resolved.path;
    MNE_FETCH(std::string, tool);
    MNE_FETCH(mne::StringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    MNE_VERIFY2(run.failedCleanly(), (tool + " with an unknown option " + run.describe()));
    MNE_VERIFY2(!std::string(mne::trimmed(run.stdErr)).empty(), (tool + " rejected an unknown option without a diagnostic on stderr"));
}

//=============================================================================================================

void TestToolExitCodes::missingRequiredInputFails_data()
{
    addContractRows(Check::MissingInput);
}

//=============================================================================================================

void TestToolExitCodes::missingRequiredInputFails()
{
    const ContractTool resolved = resolveContractTool();
    if (!resolved.skip.empty()) {
        MNE_SKIP(resolved.skip);
    }
    MNE_VERIFY2(!resolved.path.empty(), resolved.failure);
    const std::string& path = resolved.path;
    MNE_FETCH(std::string, tool);
    MNE_FETCH(mne::StringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    MNE_VERIFY2(run.failedCleanly(),
                (tool + " without its required input " + run.describe()));
    MNE_VERIFY2(!std::string(mne::trimmed(run.stdErr)).empty(),
                (tool + " failed without its required input but gave no diagnostic on stderr"));
}

//=============================================================================================================

void TestToolExitCodes::missingOptionReportedBeforeFileAccess_data()
{
    mne::test::add_column<std::string>("tool");
    mne::test::add_column<mne::StringList>("arguments");
    mne::test::add_column<std::string>("notApplicable");
    mne::test::add_column<std::string>("option");

    const auto missing = [](const std::string& tool, const std::string& option, const mne::StringList& arguments) {
        mne::test::new_row(tool + " " + option) << tool << arguments << std::string() << option;
    };
    missing("mne_brain_vision2fiff", "--out", {"--vhdr", m_sMissingFile});
    missing("mne_convert_ncov", "--meas", {"--ncov", m_sMissingFile, "--cov", m_sMissingOutFile});
    missing("mne_eximia2fiff", "--out", {"--nxe", m_sMissingFile});
    missing("mne_make_scalp_surfaces", "--out", {"--bem", m_sMissingFile});
    missing("mne_add_triggers", "--trg", {"--raw", m_sMissingFile, "--out", m_sMissingOutFile});
    missing("mne_add_triggers", "--out", {"--raw", m_sMissingFile, "--trg", m_sMissingFile});
    missing("mne_change_nave", "--nave", {"--meas", m_sMissingFile, "--out", m_sMissingOutFile});
    missing("mne_change_nave", "--out", {"--meas", m_sMissingFile, "--nave", "1"});
    missing("mne_copy_processing_history", "--to", {"--from", m_sMissingFile});
    missing("mne_cov2proj", "--out", {"--cov", m_sMissingFile});
    missing("mne_add_patch_info", "--out", {"--src", m_sMissingFile});
    missing("mne_simu", "--raw", {"--fwd", m_sMissingFile, "--out", m_sMissingOutFile});
    missing("mne_simu", "--out", {"--fwd", m_sMissingFile, "--raw", m_sMissingFile});
}

//=============================================================================================================

void TestToolExitCodes::missingOptionReportedBeforeFileAccess()
{
    const ContractTool resolved = resolveContractTool();
    if (!resolved.skip.empty()) {
        MNE_SKIP(resolved.skip);
    }
    MNE_VERIFY2(!resolved.path.empty(), resolved.failure);
    MNE_FETCH(mne::StringList, arguments);
    MNE_FETCH(std::string, option);

    clearMissingPaths();
    const ToolRun run = runToolCaptured(resolved.path, arguments);
    MNE_VERIFY2(run.failedCleanly(), run.describe());
    MNE_VERIFY2(run.stdErr.contains(option), ("expected a diagnostic naming " + option + "; " + run.describe()));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(m_sMissingFile)));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(m_sMissingOutFile)));
}

//=============================================================================================================

void TestToolExitCodes::nonexistentInputFileFails_data()
{
    addContractRows(Check::NonexistentInput);
}

//=============================================================================================================

void TestToolExitCodes::nonexistentInputFileFails()
{
    const ContractTool resolved = resolveContractTool();
    if (!resolved.skip.empty()) {
        MNE_SKIP(resolved.skip);
    }
    MNE_VERIFY2(!resolved.path.empty(), resolved.failure);
    const std::string& path = resolved.path;
    MNE_FETCH(std::string, tool);
    MNE_FETCH(mne::StringList, arguments);
    mne::StringList withPaths = arguments;

    clearMissingPaths();
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(m_sMissingFile)));

    // As QStringList::replaceInStrings()
    const auto replaceInStrings = [&withPaths](std::string_view before, const std::string& after) {
        for (std::string& argument : withPaths) {
            for (std::size_t at = argument.find(before); at != std::string::npos; at = argument.find(before, at + after.size())) {
                argument.replace(at, before.size(), after);
            }
        }
    };
    replaceInStrings("__MISSING__", m_sMissingFile);
    replaceInStrings("__MISSING_OUT__", m_sMissingOutFile);

    const ToolRun run = runToolCaptured(path, withPaths);
    MNE_VERIFY2(run.failedCleanly(),
                (tool + " with a nonexistent input file " + run.describe()));
    MNE_VERIFY2(!std::string(mne::trimmed(run.stdErr)).empty(),
                (tool + " failed on a nonexistent input file but gave no diagnostic on stderr"));
    MNE_VERIFY2(!std::filesystem::exists(mne::path_from_utf8(m_sMissingFile)),
                (tool + " created the input file it was supposed to be unable to read"));
}

//=============================================================================================================

void TestToolExitCodes::rejectedFileOperations_data()
{
    mne::test::add_column<std::string>("tool");
    mne::test::add_column<mne::StringList>("arguments");
    mne::test::add_column<std::string>("notApplicable");
    mne::test::add_column<std::string>("contents");
    mne::test::add_column<std::string>("detail");

    const auto reject = [](const std::string& tool, const std::string& reason, const mne::StringList& arguments,
                           const std::string& contents, const std::string& detail = {}) {
        mne::test::new_row(tool + " " + reason) << tool << arguments << std::string() << contents << detail;
    };
    const std::string input = mne::utf8_from_path(m_tempDir.file_path("input.txt"));
    const std::string& out = m_sMissingOutFile;
    // A regular file as the parent always blocks output, even for privileged users.
    const std::string blocked = mne::utf8_from_path(m_tempDir.file_path("input.txt") / "blocked-output");
    const std::string forward = MNE_CPP_SOURCE_DIR "/tests/test_tool_forward_surface/data/";
    const std::string preproc = MNE_CPP_SOURCE_DIR "/tests/test_tool_preproc_helpers/data/";
    const std::string meas = forward + "fwd_meas.fif";
    const std::string nxe = MNE_CPP_SOURCE_DIR "/tests/test_tool_data_pipeline/data/eximia.nxe";

    const std::string smf = "v 0 0 0\nv 10 0 0\nv 0 10 0\nf 1 2 3\n";
    for (const std::string& option : mne::StringList{"--outtri", "--outsmf", "--outfif"}) {
        reject("mne_convert_surface", option, {"--smf", input, option, blocked}, smf, "blocked-output");
    }
    reject("mne_convert_surface", "zero vertices", {"--tri", input, "--outsmf", out}, "0\n");
    reject("mne_convert_surface", "zero triangles", {"--tri", input, "--outsmf", out}, "3\n1 0 0 0\n2 10 0 0\n3 0 10 0\n0\n");
    for (const std::string& option : mne::StringList{"--fifout", "--hptsout"}) {
        reject("mne_convert_dig_data", option, {"--hpts", input, option, blocked}, "eeg 1 0 0 90\n", "blocked-output");
    }
    reject("mne_make_scalp_surfaces", "output directory", {"--bem", forward + "sphere_fit-bem.fif", "--out", blocked}, "", "blocked-output");
    reject("mne_add_triggers", "output", {"--raw", preproc + "run1_raw.fif", "--trg", input, "--out", blocked}, "300 1\n", "blocked-output");
    reject("mne_cov2proj", "output", {"--cov", preproc + "expected_run1-cov.fif", "--out", blocked}, "", "blocked-output");
    reject("mne_eximia2fiff", "output", {"--nxe", nxe, "--out", blocked}, "", "blocked-output");
    reject("mne_brain_vision2fiff", "missing data", {"--vhdr", input, "--out", out},
           "[Common Infos]\nDataFile=missing.eeg\nDataFormat=BINARY\nNumberOfChannels=1\n", "missing.eeg");
    reject("mne_convert_ncov", "bad header", {"--ncov", input, "--meas", meas, "--cov", out}, "#!binary\n", "#!binary");
    reject("mne_convert_ncov", "missing nfree", {"--ncov", input, "--meas", meas, "--cov", out}, "#!ascii\n12 6\n", "12 6");

    const std::string point = "0.001 0.002 -0.003\n";
    const mne::StringList transform = {"--trans", meas, "--in", input};
    reject("mne_transform_points", "source frame", transform + mne::StringList{"--from", "unknown", "--to", "head", "--out", out}, point, "unknown");
    reject("mne_transform_points", "target frame", transform + mne::StringList{"--from", "device", "--to", "unknown", "--out", out}, point, "unknown");
    const mne::StringList deviceToHead = transform + mne::StringList{"--from", "device", "--to", "head", "--out"};
    reject("mne_transform_points", "missing z", deviceToHead + mne::StringList{out}, point + "1 2\n", "1 2");
    reject("mne_transform_points", "invalid z", deviceToHead + mne::StringList{out}, point + "1 2 invalid\n", "invalid");
    reject("mne_transform_points", "output", deviceToHead + mne::StringList{blocked}, point, "blocked-output");
    reject("mne_sensor_locations", "unsupported frame", {"--meas", meas, "--frame", "mri", "--out", out}, "", "--frame");
    reject("mne_sensor_locations", "output", {"--meas", meas, "--out", blocked}, "", "blocked-output");
    reject("mne_simu", "out-of-range source", {"--fwd", forward + "fwd_a-fwd.fif", "--raw", preproc + "run1_raw.fif", "--source", "99999", "--out", out}, "", "99999");
}

//=============================================================================================================

void TestToolExitCodes::rejectedFileOperations()
{
    const ContractTool resolved = resolveContractTool();
    if (!resolved.skip.empty()) {
        MNE_SKIP(resolved.skip);
    }
    MNE_VERIFY2(!resolved.path.empty(), resolved.failure);
    MNE_FETCH(mne::StringList, arguments);
    MNE_FETCH(std::string, contents);
    MNE_FETCH(std::string, detail);

    clearMissingPaths();
    const std::string input = mne::utf8_from_path(m_tempDir.file_path("input.txt"));
    MNE_VERIFY(mne::test::write_file(input, contents));
    const ToolRun run = runToolCaptured(resolved.path, arguments);
    MNE_VERIFY2(run.failedCleanly(), run.describe());
    MNE_VERIFY2(!mne::trimmed(run.stdErr).empty(), run.describe());
    if (!detail.empty()) {
        MNE_VERIFY2(run.stdErr.contains(detail), ("expected a diagnostic identifying " + detail + "; " + run.describe()));
    }
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(m_sMissingOutFile)));
    MNE_VERIFY(mne::test::read_file(input) == contents);
}

//=============================================================================================================

void TestToolExitCodes::invalidListSourceSpaceInputs()
{
    const std::string listSourceSpace = findTool("mne_list_source_space");
    if (listSourceSpace.empty()) {
        MNE_SKIP("mne_list_source_space was not built in this configuration");
    }

    const std::string sourceFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/"
                                                                                "sample-oct-6-src.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(sourceFile))) {
        MNE_SKIP("source-space test data is not available");
    }

    MNE_COMPARE(runTool(listSourceSpace, {"--src", sourceFile, "--coord", "scanner"}), 1);

    const std::string malformedFile = mne::utf8_from_path(m_tempDir.file_path("malformed-source-space.fif"));
    MNE_VERIFY(mne::test::write_file(malformedFile, "not a FIFF file"));
    MNE_COMPARE(std::filesystem::file_size(mne::path_from_utf8(malformedFile)), std::uintmax_t(15));
    MNE_COMPARE(runTool(listSourceSpace, {"--src", malformedFile}), 1);

    MNE_COMPARE(runTool(listSourceSpace, {"--src", sourceFile, "--pnt", mne::utf8_from_path(m_tempDir.path())}), 1);
    MNE_COMPARE(runTool(listSourceSpace, {"--src", sourceFile, "--dip", mne::utf8_from_path(m_tempDir.path())}), 1);
}

//=============================================================================================================

void TestToolExitCodes::invalidCmneModes()
{
    const std::string computeCmne = findTool("mne_compute_cmne");
    if (computeCmne.empty()) {
        MNE_SKIP("mne_compute_cmne was not built in this configuration");
    }

    MNE_COMPARE(runTool(computeCmne, {"--mode", "unknown"}), 1);
    MNE_COMPARE(runTool(computeCmne, {"--mode", "train"}), 1);
    MNE_COMPARE(runTool(computeCmne, {"--mode", "finetune"}), 1);

    const std::string missingPython = mne::utf8_from_path(m_tempDir.file_path("missing-python"));
    const mne::StringList trainingArguments = {
        "--fwd", m_sMissingFile,
        "--cov", m_sMissingFile,
        "--epochs", m_sMissingFile,
        "--onnx-out", mne::utf8_from_path(m_tempDir.file_path("cmne.onnx")),
        "--python", missingPython};
    MNE_COMPARE(runTool(computeCmne,
                        mne::StringList{"--mode", "train"} + trainingArguments),
                1);

    const std::string existingOnnx = mne::utf8_from_path(m_tempDir.file_path("existing.onnx"));
    MNE_VERIFY(mne::test::write_file(existingOnnx, "placeholder"));
    MNE_COMPARE(std::filesystem::file_size(mne::path_from_utf8(existingOnnx)), std::uintmax_t(11));
    MNE_COMPARE(runTool(computeCmne,
                        mne::StringList{"--mode", "finetune", "--finetune", existingOnnx} + trainingArguments),
                1);
}

//=============================================================================================================

void TestToolExitCodes::projectorJsonDistinguishesEmptyFromError()
{
    const std::string listProj = findTool("mne_list_proj");
    if (listProj.empty()) {
        MNE_SKIP("mne_list_proj was not built in this configuration");
    }

    const ToolRun missing = runToolCaptured(listProj, {"--json"});
    MNE_VERIFY2(missing.failedCleanly(), missing.describe());
    MNE_VERIFY(mne::trimmed(missing.stdOut).empty());
    const auto error = mne::JSONDocument::from_json(missing.stdErr).object();
    MNE_COMPARE(error.value("code").to_string(), std::string_view("usage"));
    MNE_VERIFY(error.value("message").to_string().contains("--meas"));

    // MNE-Python 1.13.2 read_info: five channels and no SSP projectors.
    const std::string raw = MNE_CPP_SOURCE_DIR "/tests/test_tool_preproc_helpers/data/run1_raw.fif";
    const ToolRun empty = runToolCaptured(listProj, {"--json", "--meas", raw});
    MNE_VERIFY2(empty.exitCode == 0, empty.describe());
    const auto result = mne::JSONDocument::from_json(empty.stdOut).object();
    MNE_COMPARE(result.value("channels").to_int(), 5);
    MNE_VERIFY(result.value("projectors").is_array());
    MNE_VERIFY(result.value("projectors").to_array().empty());
}

//=============================================================================================================

void TestToolExitCodes::bundledCoilGeometry()
{
    const auto list = findTool("mne_list_coil_def");
    if (list.empty()) {
        MNE_SKIP("mne_list_coil_def not built");
    }
    const auto run = runToolCaptured(list, {"--json"});
    MNE_VERIFY2(run.exitCode == 0, run.describe());
    const auto result = mne::JSONDocument::from_json(run.stdOut).object();
    const auto coils = result.value("coils").to_array();
    // MNE-Python 1.13.2: Vectorview T1 planar gradiometer, normal integration rule.
    const auto coil = std::ranges::find_if(coils, [](const auto& entry) {
        return entry["type"].to_int() == 3012 && entry["accuracy"].to_string() == "normal";
    });
    MNE_VERIFY(coil != coils.end());
    MNE_COMPARE((*coil)["class"].to_string(), std::string_view("PLANAR_GRAD"));
    MNE_COMPARE((*coil)["points"].to_int(), 4);
    MNE_VERIFY(std::abs((*coil)["base"].to_double() - 0.0168) < 1e-8);
    MNE_VERIFY(std::abs((*coil)["size"].to_double() - 0.02639) < 1e-8);
}

//=============================================================================================================

void TestToolExitCodes::changeEvokedCount()
{
    const auto change = findTool("mne_change_nave");
    const auto summary = findTool("mne_evoked_data_summary");
    if (change.empty() || summary.empty()) {
        MNE_SKIP("Evoked tools not built");
    }
    const std::string input = MNE_CPP_SOURCE_DIR "/tests/test_tool_preproc_helpers/data/evoked_nobase-ave.fif";
    const auto output = mne::utf8_from_path(m_tempDir.file_path("changed-ave.fif"));
    const mne::StringList args{"--json", "--meas", input, "--out", output};
    for (const auto& options : std::vector<mne::StringList>{{"--nave", "0"}, {"--nave", "2.5"}, {"--nave", "17", "--set", "bad"}, {"--nave", "17", "--set", "2"}}) {
        const auto rejected = runToolCaptured(change, args + options);
        MNE_VERIFY2(rejected.failedCleanly(), rejected.describe());
        MNE_VERIFY(rejected.stdOut.empty());
        MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(output)));
    }
    const auto saved = runToolCaptured(change, args + mne::StringList{"--nave", "17", "--set", "1"});
    MNE_VERIFY2(saved.exitCode == 0, saved.describe());
    const auto result = mne::JSONDocument::from_json(saved.stdOut).object();
    MNE_COMPARE(result.value("previous_nave").to_int(), 5);
    MNE_COMPARE(result.value("comment").to_string(), std::string_view("Code 2"));
    MNE_COMPARE(result.value("set").to_int(), 1);
    MNE_COMPARE(result.value("nave").to_int(), 17);

    // MNE-Python 1.13.2 read_evokeds(proj=False): Code 1 and Code 2, 81 samples at 200 Hz.
    const auto reread = runToolCaptured(summary, {"--json", "--meas", output});
    MNE_VERIFY2(reread.exitCode == 0, reread.describe());
    const auto sets = mne::JSONDocument::from_json(reread.stdOut).object().value("sets").to_array();
    MNE_COMPARE(sets.size(), std::size_t(2));
    MNE_COMPARE(sets[0]["nave"].to_int(), 11);
    MNE_COMPARE(sets[1]["nave"].to_int(), 17);
    MNE_COMPARE(sets[1]["samples"].to_int(), 81);
    MNE_COMPARE(sets[1]["sfreq"].to_double(), 200.0);
    MNE_VERIFY(std::abs(sets[1]["tmin"].to_double() + 0.1) < 1e-7);
}

//=============================================================================================================

void TestToolExitCodes::volumeTransformChain()
{
    const auto collect = findTool("mne_collect_transforms");
    if (collect.empty()) {
        MNE_SKIP("mne_collect_transforms not built");
    }
    const auto volume = mne::utf8_from_path(m_tempDir.file_path("T1.mgz"));
    const auto output = mne::utf8_from_path(m_tempDir.file_path("volume-trans.fif"));
    MNE_VERIFY(mne::test::copy_file(MNE_CPP_SOURCE_DIR "/tests/test_mne_setup_mri/data/T1.mgz", volume));
    const mne::StringList args{"--json", "--mgh", volume, "--out", output};
    const auto incomplete = runToolCaptured(collect, args);
    MNE_VERIFY2(incomplete.failedCleanly(), incomplete.describe());
    MNE_VERIFY(incomplete.stdOut.empty());
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(output)));
    MNE_VERIFY(std::filesystem::create_directory(m_tempDir.file_path("transforms")));
    MNE_VERIFY(mne::test::copy_file(MNE_CPP_SOURCE_DIR "/tests/test_fiff_core_python/data/sample-talairach.xfm", mne::utf8_from_path(m_tempDir.file_path("transforms/talairach.xfm"))));
    const auto saved = runToolCaptured(collect, args);
    MNE_VERIFY2(saved.exitCode == 0, saved.describe());
    const auto links = mne::JSONDocument::from_json(saved.stdOut).object().value("transforms").to_array();
    MNE_COMPARE(links.size(), std::size_t(4));
    // Synthetic MRI centre (1, -2, 3) mm, then the sample XFM in mm. FIFF and JSON use metres.
    MNE_COMPARE(links[0]["from"].to_int(), 5);
    MNE_COMPARE(links[0]["to"].to_int(), 2002);
    const auto shift = links[0]["matrix"].to_array();
    MNE_VERIFY(std::abs(shift[0][3].to_double() - 0.001) < 1e-9);
    MNE_VERIFY(std::abs(shift[1][3].to_double() + 0.002) < 1e-9);
    MNE_VERIFY(std::abs(shift[2][3].to_double() - 0.003) < 1e-9);
    MNE_COMPARE(links[1]["from"].to_int(), 2002);
    MNE_COMPARE(links[1]["to"].to_int(), 2003);
    MNE_VERIFY(std::abs(links[1]["matrix"][1][3].to_double() + 0.019815094) < 1e-8);
    MNE_COMPARE(links[2]["to"].to_int(), 2004);
    MNE_COMPARE(links[3]["to"].to_int(), 2005);
    MNE_VERIFY(std::filesystem::file_size(mne::path_from_utf8(output)) > 0);
}

//=============================================================================================================

void TestToolExitCodes::transformPointsJson()
{
    const auto tool = findTool("mne_transform_points");
    if (tool.empty()) {
        MNE_SKIP("mne_transform_points not built");
    }
    const auto description = runToolCaptured(tool, {"--describe-json"});
    MNE_VERIFY2(description.exitCode == 0, description.describe());
    const auto schema = mne::JSONDocument::from_json(description.stdOut).object().value("result_schema");
    MNE_COMPARE(schema["properties"]["points"]["type"].to_string(), std::string_view("integer"));
    MNE_COMPARE(schema["properties"]["unit"]["enum"][0].to_string(), std::string_view("m"));

    const std::string meas = MNE_CPP_SOURCE_DIR "/tests/test_tool_forward_surface/data/fwd_meas.fif";
    const auto input = mne::utf8_from_path(m_tempDir.file_path("head-points.txt"));
    const auto output = mne::utf8_from_path(m_tempDir.file_path("device-points.txt"));
    const mne::StringList args{"--json", "--trans", meas, "--from", "HEAD", "--to", "device", "--in", input, "--out", output};
    MNE_VERIFY(mne::test::write_file(input, "0 0 0\n1 2 invalid\n"));
    const auto rejected = runToolCaptured(tool, args);
    MNE_VERIFY2(rejected.failedCleanly(), rejected.describe());
    MNE_VERIFY(rejected.stdOut.empty());
    MNE_COMPARE(mne::JSONDocument::from_json(rejected.stdErr).object().value("code").to_string(), std::string_view("format"));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(output)));

    MNE_VERIFY(mne::test::write_file(input, "0 1e100 0\n"));
    MNE_VERIFY(runToolCaptured(tool, args).failedCleanly());
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(output)));

    MNE_VERIFY(mne::test::write_file(input, "# x y z (m)\n0 0 0\n\n0.01 -0.02 0.03\n"));
    auto overwrite = args;
    overwrite.back() = input;
    MNE_VERIFY(runToolCaptured(tool, overwrite).failedCleanly());
    const auto saved = runToolCaptured(tool, args);
    MNE_VERIFY2(saved.exitCode == 0, saved.describe());
    const auto result = mne::JSONDocument::from_json(saved.stdOut).object();
    MNE_COMPARE(result.value("trans").to_string(), meas);
    MNE_COMPARE(result.value("in").to_string(), input);
    MNE_COMPARE(result.value("out").to_string(), output);
    MNE_COMPARE(result.value("from").to_string(), std::string_view("head"));
    MNE_COMPARE(result.value("to").to_string(), std::string_view("device"));
    MNE_COMPARE(result.value("from_id").to_int(), 4);
    MNE_COMPARE(result.value("to_id").to_int(), 1);
    MNE_COMPARE(result.value("unit").to_string(), std::string_view("m"));
    MNE_COMPARE(result.value("points").to_int(), 2);

    // MNE-Python 1.13.2: apply_trans(invert_transform(read_info(meas)["dev_head_t"]), points), metres.
    const auto text = mne::test::read_file(output);
    MNE_VERIFY(text);
    std::istringstream converted(*text);
    double coordinate = 0.0;
    for (double expected : {-0.001423537247, 0.010929793627, -0.064090159584, 0.010751122153, -0.014356885893, -0.039344232553}) {
        MNE_VERIFY(converted >> coordinate);
        MNE_VERIFY(std::abs(coordinate - expected) < 5e-8);
    }
    MNE_VERIFY((converted >> std::ws).eof());
}

//=============================================================================================================

void TestToolExitCodes::validFiffFileOperations()
{
    const std::string dataDir = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/";
    const std::string covFile = dataDir + "sample_audvis-cov.fif";
    const std::string evokedFile = dataDir + "sample_audvis-ave.fif";
    const std::string rawFile = dataDir + "sample_audvis_trunc_raw.fif";
    const std::string transFile = dataDir + "all-trans.fif";
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(covFile)));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(evokedFile)));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(rawFile)));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(transFile)));

    const std::string cov2proj = findTool("mne_cov2proj");
    const std::string compareFif = findTool("mne_compare_fif_files");
    if (!cov2proj.empty()) {
        const std::string outputFile = mne::utf8_from_path(m_tempDir.file_path("covariance-projections.fif"));
        MNE_COMPARE(runTool(cov2proj,
                            {"--cov", covFile, "--nproj", "2", "--out", outputFile}),
                    0);
        MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(outputFile))) > 0);
        if (!compareFif.empty()) {
            MNE_COMPARE(runTool(compareFif, {"--file1", outputFile, "--file2", outputFile}), 0);
        }
    }

    if (!compareFif.empty()) {
        MNE_COMPARE(runTool(compareFif, {"--file1", covFile, "--file2", covFile}), 0);
        MNE_COMPARE(runTool(compareFif, {"--file1", covFile, "--file2", evokedFile}), 1);
    }

    const std::string collectTransforms = findTool("mne_collect_transforms");
    if (!collectTransforms.empty()) {
        const std::string outputFile = mne::utf8_from_path(m_tempDir.file_path("collected-transforms.fif"));
        MNE_COMPARE(runTool(collectTransforms,
                            {"--meas", rawFile, "--mri", transFile, "--out", outputFile}),
                    0);
        MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(outputFile))) > 0);
        if (!compareFif.empty()) {
            MNE_COMPARE(runTool(compareFif, {"--file1", outputFile, "--file2", outputFile}), 0);
        }
    }

    const std::string addPatchInfo = findTool("mne_add_patch_info");
    const std::string listSourceSpace = findTool("mne_list_source_space");
    const std::string sourceFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/"
                                                                                "sample-oct-6-src.fif";
    if (!addPatchInfo.empty() && std::filesystem::exists(mne::path_from_utf8(sourceFile))) {
        const std::string outputFile = mne::utf8_from_path(m_tempDir.file_path("source-space-with-patches.fif"));
        MNE_COMPARE(runTool(addPatchInfo, {"--src", sourceFile, "--out", outputFile}), 0);
        MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(outputFile))) > 0);
        if (!listSourceSpace.empty()) {
            const std::string pointFile = mne::utf8_from_path(m_tempDir.file_path("source-space.pnt"));
            const std::string dipoleFile = mne::utf8_from_path(m_tempDir.file_path("source-space.dip"));
            const std::string vertexFile = mne::utf8_from_path(m_tempDir.file_path("source-space.vert"));
            MNE_COMPARE(runTool(listSourceSpace,
                                {"--src", outputFile, "--coord", "head",
                                 "--trans", mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/all-trans.fif",
                                 "--pnt", pointFile, "--dip", dipoleFile,
                                 "--vert", vertexFile}),
                        0);
            MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(pointFile))) > 0);
            MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(dipoleFile))) > 0);
            MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(vertexFile))) > 0);
        }
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestToolExitCodes, MNE_TEST(everyToolHasContractRow), MNE_TEST_DATA(helpNamesTool), MNE_TEST_DATA(versionReportsRelease), MNE_TEST_DATA(unknownOptionFails), MNE_TEST_DATA(missingRequiredInputFails), MNE_TEST_DATA(missingOptionReportedBeforeFileAccess), MNE_TEST_DATA(nonexistentInputFileFails), MNE_TEST_DATA(rejectedFileOperations), MNE_TEST(invalidListSourceSpaceInputs), MNE_TEST(invalidCmneModes), MNE_TEST(projectorJsonDistinguishesEmptyFromError), MNE_TEST(bundledCoilGeometry), MNE_TEST(changeEvokedCount), MNE_TEST(volumeTransformChain), MNE_TEST(transformPointsJson), MNE_TEST(validFiffFileOperations))
