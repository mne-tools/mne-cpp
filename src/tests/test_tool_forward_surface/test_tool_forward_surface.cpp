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
 * Every tool's argument and input errors are run as well.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/fs/fs_label.h>
#include <mne/fwd/fwd_bem.h>
#include <mne/mne/mne_forward_solution.h>
#include <mne/mne/mne_morph_map.h>
#include <mne/mne/mne_source_spaces.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <fstream>
#include <utility>

//=============================================================================================================

namespace
{

// A file in the fixture directory
QString dataFile(const QString& name)
{
    return QStringLiteral(DATA_DIR) + "/" + name;
}

std::filesystem::path fsPath(const QString& path)
{
    return mne::path_from_utf8(path.toStdString());
}

// Writes a FreeSurfer triangle surface with the vertices in mm
bool writeSurface(const QString& fileName, const Eigen::MatrixX3f& rrMm, const Eigen::MatrixX3i& tris)
{
    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&file);
    out.setByteOrder(QDataStream::BigEndian);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    file.write("\xff\xff\xfe"
               "created by test_tool_forward_surface\n\n");
    out << static_cast<qint32>(rrMm.rows()) << static_cast<qint32>(tris.rows());
    for (Eigen::Index k = 0; k < rrMm.rows(); ++k)
        out << rrMm(k, 0) << rrMm(k, 1) << rrMm(k, 2);
    for (Eigen::Index k = 0; k < tris.rows(); ++k)
        out << static_cast<qint32>(tris(k, 0)) << static_cast<qint32>(tris(k, 1)) << static_cast<qint32>(tris(k, 2));
    return out.status() == QDataStream::Ok;
}

// Copies a directory tree
bool copyTree(const QString& from, const QString& to)
{
    QDir().mkpath(to);
    for (const QFileInfo& entry : QDir(from).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString target = to + "/" + entry.fileName();
        if (entry.isDir() ? !copyTree(entry.filePath(), target) : !QFile::copy(entry.filePath(), target))
            return false;
    }
    return true;
}

} // namespace

//=============================================================================================================
/**
 * @brief Subprocess oracle tests of the forward and surface tools.
 */
class TestToolForwardSurface : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testFitSphere();
    void testFitSphereErrors();
    void testMakeMorphMaps();
    void testMorphLabels();
    void testVolumeSourceSpace();
    void testForwardSolution();
    void testForwardSolutionOptions();
    void testAverageForward();

private:
    QString tool(const QString& name) const;
    int run(const QString& name, const QStringList& args, const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment());
    void compareForward(const QString& made, const QString& reference, bool fixed);

    QTemporaryDir m_tempDir;
    QString m_sLastOutput; /**< Standard output and error of the last run(). */
};

//=============================================================================================================

QString TestToolForwardSurface::tool(const QString& name) const
{
    const QString appDir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const QString exe = name + ".exe";
#else
    const QString& exe = name;
#endif
    for (const QString& path : {appDir + "/../apps/" + exe, appDir + "/" + exe, appDir + "/../bin/" + exe}) {
        if (QFileInfo(path).isExecutable())
            return QFileInfo(path).canonicalFilePath();
    }
    return QString();
}

//=============================================================================================================

int TestToolForwardSurface::run(const QString& name, const QStringList& args, const QProcessEnvironment& env)
{
    QProcess proc;
    proc.setProcessEnvironment(env);
    proc.start(tool(name), args);
    if (!proc.waitForFinished(60000)) {
        proc.kill();
        return -1;
    }
    m_sLastOutput = QString::fromLocal8Bit(proc.readAllStandardOutput() + proc.readAllStandardError());
    return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
}

//=============================================================================================================

void TestToolForwardSurface::initTestCase()
{
    QVERIFY(m_tempDir.isValid());
    for (const QString& name : QStringList{"mne_fit_sphere_to_surf", "mne_make_morph_maps", "mne_morph_labels", "mne_volume_source_space",
                                           "mne_forward_solution", "mne_average_forward_solutions"})
        QVERIFY2(!tool(name).isEmpty(), qPrintable(name + " not found"));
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
    QVERIFY(in.good());

    for (const QString& input : QStringList{dataFile("sphere_fit.surf"), dataFile("sphere_fit-bem.fif")}) {
        const QString out = m_tempDir.filePath("sphere.txt");
        QCOMPARE(run("mne_fit_sphere_to_surf", {"--surf", input, "--out", out}), 0);
        std::ifstream result(fsPath(out));
        Eigen::Vector4d fit;
        result >> fit(0) >> fit(1) >> fit(2) >> fit(3);
        QVERIFY(!result.fail());
        // Within 0.2 mm of the same cost's optimum and of MNE-Python's algebraic fit: the simplex stops at a
        // relative cost change of 1e-5, as in MNE-C, which leaves the centre 65 um off on Linux
        QVERIFY2((fit - geometric).cwiseAbs().maxCoeff() < 2e-4, qPrintable(input + ": " + m_sLastOutput));
        QVERIFY2((fit - algebraic).cwiseAbs().maxCoeff() < 2e-4, qPrintable(input));
    }
}

//=============================================================================================================

void TestToolForwardSurface::testFitSphereErrors()
{
    QVERIFY(run("mne_fit_sphere_to_surf", {"--surf", dataFile("sphere_fit.surf")}) != 0);
    QVERIFY(m_sLastOutput.contains("Both --surf and --out are required."));
    QVERIFY(run("mne_fit_sphere_to_surf", {"--surf", m_tempDir.filePath("missing.surf"), "--out", m_tempDir.filePath("x.txt")}) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot read surface"));

    const QString tiny = m_tempDir.filePath("tiny.surf");
    Eigen::MatrixX3f rr(3, 3);
    rr << 0, 0, 0, 10, 0, 0, 0, 10, 0;
    Eigen::MatrixX3i tris(1, 3);
    tris << 0, 1, 2;
    QVERIFY(writeSurface(tiny, rr, tris));
    QVERIFY(run("mne_fit_sphere_to_surf", {"--surf", tiny, "--out", m_tempDir.filePath("x.txt")}) != 0);
    QVERIFY(m_sLastOutput.contains("Need at least 4 vertices"));

    QVERIFY(run("mne_fit_sphere_to_surf", {"--surf", dataFile("sphere_fit.surf"), "--out", m_tempDir.filePath("no/dir/x.txt")}) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot open output file"));
}

//=============================================================================================================

void TestToolForwardSurface::testMakeMorphMaps()
{
    const QString subjectsDir = m_tempDir.filePath("subjects_maps");
    QVERIFY(copyTree(dataFile("subjects"), subjectsDir));
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("SUBJECTS_DIR", subjectsDir);

    // Without --out the maps go to $SUBJECTS_DIR/morph-maps, as in MNE-C and MNE-Python
    QCOMPARE(run("mne_make_morph_maps", {"--from", "from", "--to", "to"}, env), 0);
    const QString out = subjectsDir + "/morph-maps/from-to-morph.fif";
    QVERIFY(QFileInfo::exists(out));

    for (int hemi = 0; hemi < 2; ++hemi) {
        const std::array<std::pair<std::string, std::string>, 2> directions = {{{"from", "to"}, {"to", "from"}}};
        for (const auto& [from, to] : directions) {
            auto made = mne::MNEMorphMap::read(fsPath(out), from, to, hemi);
            auto reference = mne::MNEMorphMap::read(fsPath(dataFile("from-to-morph.fif")), from, to, hemi);
            QVERIFY(made.has_value());
            QVERIFY(reference.has_value());
            const Eigen::SparseMatrix<double> a = made->toEigen();
            const Eigen::SparseMatrix<double> b = reference->toEigen();
            QCOMPARE(a.rows(), b.rows());
            QCOMPARE(a.cols(), b.cols());
            QVERIFY2(Eigen::MatrixXd(a - b).cwiseAbs().maxCoeff() < 1e-5, qPrintable(QString("%1 %2->%3").arg(hemi).arg(from.c_str(), to.c_str())));
        }
    }

    // Errors: missing subjects, no subjects directory, an output that cannot be written
    QVERIFY(run("mne_make_morph_maps", {"--from", "from"}, env) != 0);
    QVERIFY(m_sLastOutput.contains("--from and --to are required."));
    QVERIFY(run("mne_make_morph_maps", {"--from", "from", "--to", "nobody", "--out", m_tempDir.filePath("x-morph.fif")}, env) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot read the lh.sphere.reg surfaces."));
    QProcessEnvironment noDir = QProcessEnvironment::systemEnvironment();
    noDir.remove("SUBJECTS_DIR");
    QVERIFY(run("mne_make_morph_maps", {"--from", "from", "--to", "to"}, noDir) != 0);
    QVERIFY(m_sLastOutput.contains("$SUBJECTS_DIR not set."));
    QVERIFY(run("mne_make_morph_maps", {"--from", "from", "--to", "to", "--out", m_tempDir.filePath("no/dir/x-morph.fif")}, env) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot write"));
}

//=============================================================================================================

void TestToolForwardSurface::testMorphLabels()
{
    const QString subjectsDir = dataFile("subjects");
    const QString out = m_tempDir.filePath("morphed-lh.label");
    QCOMPARE(run("mne_morph_labels", {"--from", "from", "--to", "to", "--subjects_dir", subjectsDir, "--hemi", "lh", "--label", dataFile("lh.input.label"), "--out", out}),
             0);

    // The nearest "to" vertices of the label's vertices on lh.sphere.reg, at their lh.white positions (in mm on disk)
    mne::FsLabel made, reference;
    QVERIFY(mne::FsLabel::read(fsPath(out), made));
    QVERIFY(mne::FsLabel::read(fsPath(dataFile("morphed-lh.label")), reference));
    QVERIFY(made.vertices == reference.vertices);
    QVERIFY2((made.pos - reference.pos).cwiseAbs().maxCoeff() < 1e-7f, qPrintable(m_sLastOutput));

    // Errors: every required option, the subjects directory, and each input
    const QStringList full = {"--from", "from", "--to", "to", "--subjects_dir", subjectsDir, "--hemi", "lh",
                              "--label", dataFile("lh.input.label"), "--out", out};
    const QList<QPair<int, QString>> dropped = {{0, "--from and --to are required."}, {6, "--hemi is required."}, {8, "--label is required."}, {10, "--out is required."}};
    for (const auto& [index, message] : dropped) {
        QStringList args = full;
        args.remove(index, 2);
        QVERIFY2(run("mne_morph_labels", args) != 0, qPrintable(message));
        QVERIFY2(m_sLastOutput.contains(message), qPrintable(m_sLastOutput));
    }
    QProcessEnvironment noDir = QProcessEnvironment::systemEnvironment();
    noDir.remove("SUBJECTS_DIR");
    QStringList args = full;
    args.remove(4, 2);
    QVERIFY(run("mne_morph_labels", args, noDir) != 0);
    QVERIFY(m_sLastOutput.contains("$SUBJECTS_DIR not set."));

    const QList<QPair<QStringList, QString>> inputs = {
        {{"--from", "nobody", "--to", "to"}, "Cannot read source sphere"},
        {{"--from", "from", "--to", "nobody"}, "Cannot read dest sphere"},
        {{"--from", "to", "--to", "from"}, "Cannot read dest white surface"},
    };
    for (const auto& [subjects, message] : inputs) {
        QVERIFY(run("mne_morph_labels", QStringList(subjects) << full.mid(4)) != 0);
        QVERIFY2(m_sLastOutput.contains(message), qPrintable(m_sLastOutput));
    }
    QStringList badLabel = full;
    badLabel[9] = m_tempDir.filePath("missing-lh.label");
    QVERIFY(run("mne_morph_labels", badLabel) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot read label"));
    QStringList badOut = full;
    badOut[11] = m_tempDir.filePath("no/dir/out-lh.label");
    QVERIFY(run("mne_morph_labels", badOut) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot write"));
}

//=============================================================================================================

void TestToolForwardSurface::testVolumeSourceSpace()
{
    // The inner skull is the second surface of the BEM; grid, mindist and exclude as in the generator
    const QString out = m_tempDir.filePath("vol-src.fif");
    QCOMPARE(run("mne_volume_source_space", {"--bem", dataFile("vol_bem.fif"), "--grid", "20", "--mindist", "5", "--exclude", "11", "--out", out}), 0);

    auto made = mne::MNESourceSpaces::read(fsPath(out), false);
    QVERIFY2(made.has_value(), qPrintable(m_sLastOutput));
    auto reference = mne::MNESourceSpaces::read(fsPath(dataFile("vol-src-reference.fif")), false);
    QVERIFY(reference.has_value());
    QCOMPARE(made->size(), 1);
    const mne::MNESourceSpace& sp = (*made)[0];
    const mne::MNESourceSpace& ref = (*reference)[0];
    QCOMPARE(sp.np, ref.np);
    QCOMPARE(sp.nuse, ref.nuse);
    QVERIFY(sp.vertno == ref.vertno);
    QVERIFY((sp.rr - ref.rr).cwiseAbs().maxCoeff() < 1e-6f);

    // Errors
    QVERIFY(run("mne_volume_source_space", {"--out", out}) != 0);
    QVERIFY(m_sLastOutput.contains("--bem is required."));
    QVERIFY(run("mne_volume_source_space", {"--bem", dataFile("vol_bem.fif")}) != 0);
    QVERIFY(m_sLastOutput.contains("--out is required."));
    QVERIFY(run("mne_volume_source_space", {"--bem", m_tempDir.filePath("missing-bem.fif"), "--out", out}) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot read BEM"));
    QVERIFY(run("mne_volume_source_space", {"--bem", dataFile("vol_bem.fif"), "--out", m_tempDir.filePath("no/dir/vol-src.fif")}) != 0);
    QVERIFY(m_sLastOutput.contains("Cannot write output file"));
}

//=============================================================================================================

void TestToolForwardSurface::compareForward(const QString& made, const QString& reference, bool fixed)
{
    auto fwd = mne::MNEForwardSolution::read(fsPath(made));
    QVERIFY2(fwd.has_value(), qPrintable(m_sLastOutput));
    auto ref = mne::MNEForwardSolution::read(fsPath(reference));
    QVERIFY(ref.has_value());
    QCOMPARE(fwd->nsource, ref->nsource);
    QCOMPARE(fwd->sol.data.rows(), ref->sol.data.rows());
    QVERIFY(fwd->sol.row_names == ref->sol.row_names);

    // MNE-Python's free solution, or its component along the source normals (0, 0, 1) for a fixed one
    Eigen::MatrixXd expected = ref->sol.data;
    if (fixed) {
        expected.resize(ref->sol.data.rows(), ref->nsource);
        for (int k = 0; k < ref->nsource; ++k)
            expected.col(k) = ref->sol.data.col(3 * k + 2);
    }
    // MEG in the sphere is exact (1e-5 of the row maximum); EEG uses fitted Berg dipoles, which MNE-C and MNE-Python
    // fit with different optimisers, so it agrees to 3e-3
    QCOMPARE(fwd->sol.data.cols(), expected.cols());
    for (Eigen::Index r = 0; r < expected.rows(); ++r) {
        const std::string& name = ref->sol.row_names[static_cast<std::size_t>(r)];
        const double tolerance = name.starts_with("EEG") ? 3e-3 : 1e-5;
        const double scale = expected.row(r).cwiseAbs().maxCoeff();
        QVERIFY2((fwd->sol.data.row(r) - expected.row(r)).cwiseAbs().maxCoeff() < tolerance * scale, name.c_str());
    }
}

//=============================================================================================================

void TestToolForwardSurface::testForwardSolution()
{
    // MEG and EEG in the sphere model of mne.make_sphere_model(r0=(0, 0, 0.04), head_radius=0.09)
    const QString out = m_tempDir.filePath("sphere-fwd.fif");
    QCOMPARE(run("mne_forward_solution", {"--meg", "--eeg", "--accurate", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans", "--origin", "0:0:40", "--eegrad", "90", "--mindist", "0", "--fwd", out}),
             0);
    compareForward(out, dataFile("fwd_a-fwd.fif"), false);

    // Fixed orientation along the source normals, with the gradient, in MRI coordinates (identical to head here)
    const QString trans = m_tempDir.filePath("identity-trans.txt");
    QFile transFile(trans);
    QVERIFY(transFile.open(QIODevice::WriteOnly | QIODevice::Text));
    transFile.write("1 0 0 0\n0 1 0 0\n0 0 1 0\n0 0 0 1\n");
    transFile.close();
    const QString fixed = m_tempDir.filePath("sphere-fixed-fwd.fif");
    QCOMPARE(run("mne_forward_solution", {"--meg", "--eeg", "--accurate", "--fixed", "--grad", "--mricoord", "--all", "--includeall", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--trans", trans, "--origin", "0:0:40", "--eegrad", "90", "--fwd", fixed}),
             0);
    compareForward(fixed, dataFile("fwd_a-fwd.fif"), true);
    auto fwd = mne::MNEForwardSolution::read(fsPath(fixed));
    QVERIFY(fwd.has_value());
    QCOMPARE(fwd->sol_grad.data.rows(), fwd->sol.data.rows());
    QCOMPARE(fwd->sol_grad.data.cols(), 3 * fwd->nsource);
}

//=============================================================================================================

void TestToolForwardSurface::testForwardSolutionOptions()
{
    const QStringList base = {"--meg", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--fwd", m_tempDir.filePath("opt-fwd.fif")};
    const QList<QPair<QStringList, QString>> cases = {
        {{"--notrans", "--origin", "1:2"}, "Could not interpret the origin."},
        {{"--notrans", "--origin", "a:b:c"}, "Could not interpret the origin."},
        {{"--notrans", "--eeg", "--eegrad", "-5"}, "Radius must be a positive number."},
        {{"--notrans", "--mindist", "abc"}, "Could not interpret the distance."},
    };
    for (const auto& [extra, message] : cases) {
        QVERIFY2(run("mne_forward_solution", QStringList(base) << extra) != 0, qPrintable(extra.join(' ')));
        QVERIFY2(m_sLastOutput.contains(message), qPrintable(m_sLastOutput));
    }

    // Options that reach the computation, which then fails on the missing inputs they name
    const QStringList failing[] = {
        {"--mri", m_tempDir.filePath("missing-trans.fif"), "--origin", "0:0:40"},
        {"--trans", m_tempDir.filePath("missing-trans.txt"), "--origin", "0:0:40"},
        {"--notrans", "--bem", m_tempDir.filePath("missing-bem.fif"), "--mindist", "-1", "--mindistout", m_tempDir.filePath("omit.txt")},
        {"--notrans", "--eeg", "--eegscalp", "--eegmodels", m_tempDir.filePath("missing-models.txt"), "--eegmodel", "Nope", "--origin", "0:0:40"},
        {"--notrans", "--origin", "0:0:40", "--label", m_tempDir.filePath("missing-lh.label")},
    };
    for (const QStringList& extra : failing)
        QVERIFY2(run("mne_forward_solution", QStringList(base) << extra) != 0, qPrintable(extra.join(' ') + ": " + m_sLastOutput));

    // Settings that fail the integrity check: no output file
    QVERIFY(run("mne_forward_solution", {"--meg", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans"}) != 0);

    // An output that cannot be written
    QVERIFY(run("mne_forward_solution", {"--meg", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans", "--origin", "0:0:40", "--fwd", m_tempDir.filePath("no/dir/x-fwd.fif")}) != 0);
}

//=============================================================================================================

void TestToolForwardSurface::testAverageForward()
{
    // Weights 1 and 3 are normalised to 0.25 and 0.75, as in mne.average_forward_solutions
    const QString out = m_tempDir.filePath("avg-fwd.fif");
    QCOMPARE(run("mne_average_forward_solutions", {"--fwd", dataFile("fwd_a-fwd.fif"), "--fwd", dataFile("fwd_b-fwd.fif"), "--weights", "1,3", "--out", out}), 0);
    compareForward(out, dataFile("avg-fwd.fif"), false);

    // The same from a list file with a comment and a blank line
    const QString list = m_tempDir.filePath("fwds.txt");
    QFile listFile(list);
    QVERIFY(listFile.open(QIODevice::WriteOnly | QIODevice::Text));
    listFile.write(("# forward solutions\n" + dataFile("fwd_a-fwd.fif") + "\n\n  " + dataFile("fwd_b-fwd.fif") + "\n").toUtf8());
    listFile.close();
    const QString outList = m_tempDir.filePath("avg-list-fwd.fif");
    QCOMPARE(run("mne_average_forward_solutions", {"--listfile", list, "--weights", "1,3", "--out", outList}), 0);
    compareForward(outList, dataFile("avg-fwd.fif"), false);

    // Equal weights: the plain mean
    const QString outEqual = m_tempDir.filePath("avg-equal-fwd.fif");
    QCOMPARE(run("mne_average_forward_solutions", {"--fwd", dataFile("fwd_a-fwd.fif"), "--fwd", dataFile("fwd_a-fwd.fif"), "--out", outEqual}), 0);
    compareForward(outEqual, dataFile("fwd_a-fwd.fif"), false);

    // A fixed-orientation solution has other dimensions
    const QString fixed = m_tempDir.filePath("avg-fixed-fwd.fif");
    QCOMPARE(run("mne_forward_solution", {"--meg", "--eeg", "--accurate", "--fixed", "--src", dataFile("fwd-src.fif"), "--meas", dataFile("fwd_meas.fif"), "--notrans", "--origin", "0:0:40", "--fwd", fixed}),
             0);

    const QString a = dataFile("fwd_a-fwd.fif");
    const QList<QPair<QStringList, QString>> cases = {
        {{"--fwd", a, "--out", out}, "At least 2 forward solutions are required."},
        {{"--fwd", a, "--fwd", a}, "--out is required."},
        {{"--fwd", a, "--fwd", a, "--weights", "1,2,3", "--out", out}, "doesn't match number of files"},
        {{"--listfile", m_tempDir.filePath("missing.txt"), "--out", out}, "Cannot open list file"},
        {{"--fwd", m_tempDir.filePath("missing-fwd.fif"), "--fwd", a, "--out", out}, ""},
        {{"--fwd", a, "--fwd", m_tempDir.filePath("missing-fwd.fif"), "--out", out}, ""},
        {{"--fwd", a, "--fwd", fixed, "--out", out}, "dimension mismatch"},
        {{"--fwd", a, "--fwd", a, "--out", m_tempDir.filePath("no/dir/x-fwd.fif")}, ""},
    };
    for (const auto& [args, message] : cases) {
        QVERIFY2(run("mne_average_forward_solutions", args) != 0, qPrintable(args.join(' ')));
        QVERIFY2(m_sLastOutput.contains(message), qPrintable(m_sLastOutput));
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestToolForwardSurface)
#include "test_tool_forward_surface.moc"
