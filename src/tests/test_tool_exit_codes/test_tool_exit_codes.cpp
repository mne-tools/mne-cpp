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
 * Message text is deliberately not asserted on. Wording changes for good
 * reasons and a test that pins it down turns every improvement to an error
 * message into a test failure. The exit status and the presence of a
 * diagnostic are the parts other programs depend on.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

namespace
{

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
    QString sourceDir;                  /**< Directory of the executable's CMakeLists.txt, relative to src/. */
    QStringList nonexistentInput;       /**< Arguments that name a nonexistent input file. */
    QStringList missingInput;           /**< Arguments that omit a required input; empty runs the bare tool. */
    QMap<Check, QString> notApplicable; /**< Checks the tool cannot satisfy, with the reason. */

    /** The executable name, the last component of the source directory. */
    QString name() const
    {
        return sourceDir.section('/', -1);
    }

    /** This row with @p check marked as not applicable for @p reason. */
    ToolContract without(Check check, const QString& reason) const
    {
        ToolContract row = *this;
        row.notApplicable.insert(check, reason);
        return row;
    }

    /** This row with @p arguments as the missing-input case instead of running the bare tool. */
    ToolContract missing(const QStringList& arguments) const
    {
        ToolContract row = *this;
        row.missingInput = arguments;
        return row;
    }
};

ToolContract tool(const QString& sourceDir, const QStringList& nonexistentInput)
{
    return ToolContract{sourceDir, nonexistentInput, {}, {}};
}

// Placeholders for a missing input and output path
// NOLINTNEXTLINE(bugprone-throwing-static-initialization): QStringLiteral data is static and does not allocate
const QString M = QStringLiteral("__MISSING__");
// NOLINTNEXTLINE(bugprone-throwing-static-initialization): QStringLiteral data is static and does not allocate
const QString O = QStringLiteral("__MISSING_OUT__");

/** The contract table: one row per executable in src/tools, plus command-line tools that live elsewhere. */
const QList<ToolContract>& contractTable()
{
    static const QList<ToolContract> table = {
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

        // Command-line tools outside src/tools
        tool("apps/mne_dipole_fit", {"--meas", M, "--dip", O, "--meg"}),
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
    QString stdOut;        /**< Everything written to stdout. */
    QString stdErr;        /**< Everything written to stderr. */

    /** Whether the tool ended normally with a non-zero status. */
    bool failedCleanly() const
    {
        return started && finished && !crashed && exitCode != 0;
    }

    /** A short description of the outcome for failure messages. */
    QString describe() const
    {
        if (!started)
            return QStringLiteral("could not be started");
        if (!finished)
            return QStringLiteral("did not finish in time");
        if (crashed)
            return QStringLiteral("crashed; stderr: ") + stdErr.trimmed().left(300);
        return QStringLiteral("exited %1; stderr: ").arg(exitCode) + stdErr.trimmed().left(300);
    }
};

/** The tool of a data row as resolved for one check. */
struct ContractTool
{
    QString path;    /**< The executable, empty when the check is skipped or failed. */
    QString skip;    /**< Why the check is skipped, empty otherwise. */
    QString failure; /**< Why the check fails before running the tool, empty otherwise. */
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestToolExitCodes
 *
 * @brief The TestToolExitCodes class checks the command-line contract of every tool.
 *
 */
class TestToolExitCodes : public QObject
{
    Q_OBJECT

public:
    TestToolExitCodes();

private slots:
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
    void nonexistentInputFileFails_data();
    void nonexistentInputFileFails();
    void invalidListSourceSpaceInputs();
    void invalidCmneModes();
    void validFiffFileOperations();

private:
    /** Locate a tool next to the test binary, or an empty string when it was not built. */
    QString findTool(const QString& name) const;

    /** Give the child process a chance of finding the Qt and MNE-CPP libraries, and a deterministic environment. */
    void setupProcess(QProcess& proc) const;

    /** Run a tool and capture its exit status and output. */
    ToolRun runToolCaptured(const QString& path, const QStringList& arguments) const;

    /** Run a tool and return its exit code, or -1 when it could not be run at all. */
    int runTool(const QString& path, const QStringList& arguments) const;

    /** Delete anything a previous case left behind at the missing-input paths. */
    void clearMissingPaths() const;

    /** Add one data row per table row for @p check. */
    void addContractRows(Check check) const;

    /** Resolve the tool of the current data row: its path, why the check is skipped, or why the test fails. */
    ContractTool resolveContractTool() const;

    QTemporaryDir m_tempDir;
    QString m_sMissingFile;
    QString m_sMissingOutFile;
    QString m_sWorkDir;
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
    QVERIFY(m_tempDir.isValid());
    m_sMissingFile = m_tempDir.path() + "/no_such_file.fif";
    m_sMissingOutFile = m_tempDir.path() + "/no_such_output.fif";
    // Tools that write next to the current directory do so here, not in the build tree
    m_sWorkDir = m_tempDir.path() + "/work";
    QVERIFY(QDir().mkpath(m_sWorkDir));
}

//=============================================================================================================

void TestToolExitCodes::clearMissingPaths() const
{
    for (const QString& path : {m_sMissingFile, m_sMissingOutFile}) {
        QFile::remove(path);
        QDir(path).removeRecursively();
    }
}

//=============================================================================================================

QString TestToolExitCodes::findTool(const QString& name) const
{
    const QString appDir = QCoreApplication::applicationDirPath();

#ifdef Q_OS_WIN
    const QString suffix = ".exe";
#else
    const QString suffix = QString();
#endif

    const QStringList candidates = {
        appDir + "/" + name + suffix,
        appDir + "/../apps/" + name + suffix,
        appDir + "/../bin/" + name + suffix,
        // Tools with a GUI mode are macOS app bundles when BUILD_MAC_APP_BUNDLE is on.
        appDir + "/../bin/" + name + ".app/Contents/MacOS/" + name};

    for (const QString& path : candidates) {
        const QFileInfo info(path);
        if (info.exists() && info.isExecutable()) {
            return info.canonicalFilePath();
        }
    }

    return QString();
}

//=============================================================================================================

void TestToolExitCodes::setupProcess(QProcess& proc) const
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();

    // The Windows loader does not resolve ".." inside PATH entries, so these
    // have to be cleaned into absolute paths before they are of any use.
    const QString qtBinDir = QDir::cleanPath(
        QCoreApplication::applicationDirPath() + "/../../../src/3rdparty/qt/dynamic/bin");
    const QString appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());

#ifdef Q_OS_WIN
    const QChar separator = ';';
#else
    const QChar separator = ':';
#endif

    env.insert("PATH", appDir + separator + qtBinDir + separator + env.value("PATH"));
    env.insert("QT_QPA_PLATFORM", "offscreen");

    // The FreeSurfer tools fall back to these variables; a developer's own
    // setup must not decide which input the contract checks see.
    env.remove("SUBJECTS_DIR");
    env.remove("SUBJECT");
    env.insert("FREESURFER_HOME", m_tempDir.path() + "/no_freesurfer_home");

    proc.setProcessEnvironment(env);
    proc.setWorkingDirectory(m_sWorkDir);
    // A tool that asks for confirmation must not wait for the test
    proc.setStandardInputFile(QProcess::nullDevice());
}

//=============================================================================================================

ToolRun TestToolExitCodes::runToolCaptured(const QString& path, const QStringList& arguments) const
{
    ToolRun run;
    QProcess proc;
    setupProcess(proc);
    proc.start(path, arguments);

    run.started = proc.waitForStarted(30000);
    if (!run.started) {
        return run;
    }
    run.finished = proc.waitForFinished(120000);
    if (!run.finished) {
        proc.kill();
        proc.waitForFinished(5000);
        return run;
    }
    run.crashed = proc.exitStatus() != QProcess::NormalExit;
    run.exitCode = run.crashed ? -1 : proc.exitCode();
    run.stdOut = QString::fromLocal8Bit(proc.readAllStandardOutput());
    run.stdErr = QString::fromLocal8Bit(proc.readAllStandardError());
    return run;
}

//=============================================================================================================

int TestToolExitCodes::runTool(const QString& path, const QStringList& arguments) const
{
    const ToolRun run = runToolCaptured(path, arguments);
    return run.started && run.finished && !run.crashed ? run.exitCode : -1;
}

//=============================================================================================================

void TestToolExitCodes::addContractRows(Check check) const
{
    QTest::addColumn<QString>("tool");
    QTest::addColumn<QStringList>("arguments");
    QTest::addColumn<QString>("notApplicable");

    for (const ToolContract& row : contractTable()) {
        QStringList arguments;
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
        QTest::newRow(row.name().toUtf8().constData()) << row.name() << arguments << row.notApplicable.value(check);
    }
}

//=============================================================================================================

ContractTool TestToolExitCodes::resolveContractTool() const
{
    QFETCH(QString, tool);
    QFETCH(QString, notApplicable);

    ContractTool resolved;
    if (!notApplicable.isEmpty()) {
        resolved.skip = "not applicable: " + notApplicable;
        return resolved;
    }

    resolved.path = findTool(tool);
    if (resolved.path.isEmpty()) {
        // Only a tool switched off in this configuration may be absent
        const QStringList built = QStringLiteral(BUILT_CLI_TOOLS).split(',', Qt::SkipEmptyParts);
        if (built.contains(tool)) {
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
    const QDir sourceRoot(QDir::cleanPath(QStringLiteral(MNE_CPP_SOURCE_DIR)));
    QVERIFY2(sourceRoot.exists("tools"), qPrintable("no src/tools below " + sourceRoot.path()));

    // A tool is a directory below src/tools whose CMakeLists.txt adds an executable
    static const QRegularExpression executable(QStringLiteral("^\\s*(qt_)?add_executable\\s*\\("),
                                               QRegularExpression::MultilineOption);
    QSet<QString> toolDirs;
    QDirIterator it(sourceRoot.filePath("tools"), {"CMakeLists.txt"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QFile file(it.next());
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
        if (executable.match(QString::fromUtf8(file.readAll())).hasMatch()) {
            toolDirs.insert(sourceRoot.relativeFilePath(QFileInfo(file.fileName()).path()));
        }
    }
    QVERIFY2(!toolDirs.isEmpty(), "no executables found below src/tools");

    QSet<QString> rowDirs;
    QSet<QString> rowNames;
    for (const ToolContract& row : contractTable()) {
        QVERIFY2(!rowDirs.contains(row.sourceDir), qPrintable("duplicate contract row: " + row.sourceDir));
        QVERIFY2(!rowNames.contains(row.name()), qPrintable("duplicate tool name: " + row.name()));
        rowDirs.insert(row.sourceDir);
        rowNames.insert(row.name());
        for (const QString& reason : row.notApplicable) {
            QVERIFY2(!reason.trimmed().isEmpty(), qPrintable(row.name() + " skips a check without a reason"));
        }
        if (!row.sourceDir.startsWith("tools/")) {
            QVERIFY2(sourceRoot.exists(row.sourceDir), qPrintable("contract row for a missing directory: " + row.sourceDir));
        }
    }

    QStringList withoutRow = QSet<QString>(toolDirs).subtract(rowDirs).values();
    withoutRow.sort();
    QVERIFY2(withoutRow.isEmpty(),
             qPrintable("tools without a row in the contract table: " + withoutRow.join(", ")));

    QStringList stale;
    for (const QString& dir : rowDirs) {
        if (dir.startsWith("tools/") && !toolDirs.contains(dir)) {
            stale.append(dir);
        }
    }
    stale.sort();
    QVERIFY2(stale.isEmpty(), qPrintable("contract rows without a tool in src/tools: " + stale.join(", ")));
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
    if (!resolved.skip.isEmpty()) {
        QSKIP(qPrintable(resolved.skip));
    }
    QVERIFY2(!resolved.path.isEmpty(), qPrintable(resolved.failure));
    const QString& path = resolved.path;
    QFETCH(QString, tool);
    QFETCH(QStringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    QVERIFY2(run.started && run.finished && !run.crashed, qPrintable(tool + " --help " + run.describe()));
    QVERIFY2(run.exitCode == 0, qPrintable(tool + " --help " + run.describe()));
    QVERIFY2((run.stdOut + run.stdErr).contains(tool), qPrintable(tool + " --help does not name the tool"));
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
    if (!resolved.skip.isEmpty()) {
        QSKIP(qPrintable(resolved.skip));
    }
    QVERIFY2(!resolved.path.isEmpty(), qPrintable(resolved.failure));
    const QString& path = resolved.path;
    QFETCH(QString, tool);
    QFETCH(QStringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    QVERIFY2(run.started && run.finished && !run.crashed, qPrintable(tool + " --version " + run.describe()));
    QVERIFY2(run.exitCode == 0, qPrintable(tool + " --version " + run.describe()));
    QVERIFY2((run.stdOut + run.stdErr).contains(QStringLiteral(MNE_CPP_VERSION)),
             qPrintable(tool + " --version does not report " MNE_CPP_VERSION ": " + run.stdOut.trimmed().left(200)));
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
    if (!resolved.skip.isEmpty()) {
        QSKIP(qPrintable(resolved.skip));
    }
    QVERIFY2(!resolved.path.isEmpty(), qPrintable(resolved.failure));
    const QString& path = resolved.path;
    QFETCH(QString, tool);
    QFETCH(QStringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    QVERIFY2(run.failedCleanly(), qPrintable(tool + " with an unknown option " + run.describe()));
    QVERIFY2(!run.stdErr.trimmed().isEmpty(), qPrintable(tool + " rejected an unknown option without a diagnostic on stderr"));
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
    if (!resolved.skip.isEmpty()) {
        QSKIP(qPrintable(resolved.skip));
    }
    QVERIFY2(!resolved.path.isEmpty(), qPrintable(resolved.failure));
    const QString& path = resolved.path;
    QFETCH(QString, tool);
    QFETCH(QStringList, arguments);

    const ToolRun run = runToolCaptured(path, arguments);
    QVERIFY2(run.failedCleanly(),
             qPrintable(tool + " without its required input " + run.describe()));
    QVERIFY2(!run.stdErr.trimmed().isEmpty(),
             qPrintable(tool + " failed without its required input but gave no diagnostic on stderr"));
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
    if (!resolved.skip.isEmpty()) {
        QSKIP(qPrintable(resolved.skip));
    }
    QVERIFY2(!resolved.path.isEmpty(), qPrintable(resolved.failure));
    const QString& path = resolved.path;
    QFETCH(QString, tool);
    QFETCH(QStringList, arguments);

    clearMissingPaths();
    QVERIFY(!QFileInfo::exists(m_sMissingFile));

    arguments.replaceInStrings("__MISSING__", m_sMissingFile);
    arguments.replaceInStrings("__MISSING_OUT__", m_sMissingOutFile);

    const ToolRun run = runToolCaptured(path, arguments);
    QVERIFY2(run.failedCleanly(),
             qPrintable(tool + " with a nonexistent input file " + run.describe()));
    QVERIFY2(!run.stdErr.trimmed().isEmpty(),
             qPrintable(tool + " failed on a nonexistent input file but gave no diagnostic on stderr"));
    QVERIFY2(!QFileInfo::exists(m_sMissingFile),
             qPrintable(tool + " created the input file it was supposed to be unable to read"));
}

//=============================================================================================================

void TestToolExitCodes::invalidListSourceSpaceInputs()
{
    const QString listSourceSpace = findTool("mne_list_source_space");
    if (listSourceSpace.isEmpty()) {
        QSKIP("mne_list_source_space was not built in this configuration");
    }

    const QString sourceFile = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/"
                                                                        "sample-oct-6-src.fif";
    if (!QFileInfo::exists(sourceFile)) {
        QSKIP("source-space test data is not available");
    }

    QCOMPARE(runTool(listSourceSpace, {"--src", sourceFile, "--coord", "scanner"}), 1);

    const QString malformedFile = m_tempDir.filePath("malformed-source-space.fif");
    QFile file(malformedFile);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not a FIFF file"), 15);
    file.close();
    QCOMPARE(runTool(listSourceSpace, {"--src", malformedFile}), 1);

    QCOMPARE(runTool(listSourceSpace, {"--src", sourceFile, "--pnt", m_tempDir.path()}), 1);
    QCOMPARE(runTool(listSourceSpace, {"--src", sourceFile, "--dip", m_tempDir.path()}), 1);
}

//=============================================================================================================

void TestToolExitCodes::invalidCmneModes()
{
    const QString computeCmne = findTool("mne_compute_cmne");
    if (computeCmne.isEmpty()) {
        QSKIP("mne_compute_cmne was not built in this configuration");
    }

    QCOMPARE(runTool(computeCmne, {"--mode", "unknown"}), 1);
    QCOMPARE(runTool(computeCmne, {"--mode", "train"}), 1);
    QCOMPARE(runTool(computeCmne, {"--mode", "finetune"}), 1);

    const QString missingPython = m_tempDir.filePath("missing-python");
    const QStringList trainingArguments = {
        "--fwd", m_sMissingFile,
        "--cov", m_sMissingFile,
        "--epochs", m_sMissingFile,
        "--onnx-out", m_tempDir.filePath("cmne.onnx"),
        "--python", missingPython};
    QCOMPARE(runTool(computeCmne,
                     QStringList{"--mode", "train"} + trainingArguments),
             1);

    const QString existingOnnx = m_tempDir.filePath("existing.onnx");
    QFile onnxFile(existingOnnx);
    QVERIFY(onnxFile.open(QIODevice::WriteOnly));
    QCOMPARE(onnxFile.write("placeholder"), 11);
    onnxFile.close();
    QCOMPARE(runTool(computeCmne,
                     QStringList{"--mode", "finetune", "--finetune", existingOnnx} + trainingArguments),
             1);
}

//=============================================================================================================

void TestToolExitCodes::validFiffFileOperations()
{
    const QString dataDir = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/";
    const QString covFile = dataDir + "sample_audvis-cov.fif";
    const QString evokedFile = dataDir + "sample_audvis-ave.fif";
    const QString rawFile = dataDir + "sample_audvis_trunc_raw.fif";
    const QString transFile = dataDir + "all-trans.fif";
    QVERIFY(QFileInfo::exists(covFile));
    QVERIFY(QFileInfo::exists(evokedFile));
    QVERIFY(QFileInfo::exists(rawFile));
    QVERIFY(QFileInfo::exists(transFile));

    const QString cov2proj = findTool("mne_cov2proj");
    const QString compareFif = findTool("mne_compare_fif_files");
    if (!cov2proj.isEmpty()) {
        const QString outputFile = m_tempDir.filePath("covariance-projections.fif");
        QCOMPARE(runTool(cov2proj,
                         {"--cov", covFile, "--nproj", "2", "--out", outputFile}),
                 0);
        QVERIFY(QFileInfo(outputFile).size() > 0);
        if (!compareFif.isEmpty()) {
            QCOMPARE(runTool(compareFif, {"--file1", outputFile, "--file2", outputFile}), 0);
        }
    }

    if (!compareFif.isEmpty()) {
        QCOMPARE(runTool(compareFif, {"--file1", covFile, "--file2", covFile}), 0);
        QCOMPARE(runTool(compareFif, {"--file1", covFile, "--file2", evokedFile}), 1);
    }

    const QString collectTransforms = findTool("mne_collect_transforms");
    if (!collectTransforms.isEmpty()) {
        const QString outputFile = m_tempDir.filePath("collected-transforms.fif");
        QCOMPARE(runTool(collectTransforms,
                         {"--meas", rawFile, "--mri", transFile, "--out", outputFile}),
                 0);
        QVERIFY(QFileInfo(outputFile).size() > 0);
        if (!compareFif.isEmpty()) {
            QCOMPARE(runTool(compareFif, {"--file1", outputFile, "--file2", outputFile}), 0);
        }
    }

    const QString addPatchInfo = findTool("mne_add_patch_info");
    const QString listSourceSpace = findTool("mne_list_source_space");
    const QString sourceFile = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/"
                                                                        "sample-oct-6-src.fif";
    if (!addPatchInfo.isEmpty() && QFileInfo::exists(sourceFile)) {
        const QString outputFile = m_tempDir.filePath("source-space-with-patches.fif");
        QCOMPARE(runTool(addPatchInfo, {"--src", sourceFile, "--out", outputFile}), 0);
        QVERIFY(QFileInfo(outputFile).size() > 0);
        if (!listSourceSpace.isEmpty()) {
            const QString pointFile = m_tempDir.filePath("source-space.pnt");
            const QString dipoleFile = m_tempDir.filePath("source-space.dip");
            const QString vertexFile = m_tempDir.filePath("source-space.vert");
            QCOMPARE(runTool(listSourceSpace,
                             {"--src", outputFile, "--coord", "head",
                              "--pnt", pointFile, "--dip", dipoleFile,
                              "--vert", vertexFile}),
                     0);
            QVERIFY(QFileInfo(pointFile).size() > 0);
            QVERIFY(QFileInfo(dipoleFile).size() > 0);
            QVERIFY(QFileInfo(vertexFile).size() > 0);
        }
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestToolExitCodes)
#include "test_tool_exit_codes.moc"
