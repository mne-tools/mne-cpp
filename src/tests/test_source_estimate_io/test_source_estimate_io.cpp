//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_source_estimate_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for source estimate extended I/O (CSV, matrix export).
 */

#include <mne/inv/inv_source_estimate_io.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/fs/fs_label.h>

#include <QtTest>
#include <QObject>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <Eigen/Core>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace mne;
using namespace Eigen;

class TestSourceEstimateIO : public QObject
{
    Q_OBJECT

private:
    static std::string read_text(const std::filesystem::path& path)
    {
        std::ifstream in(path);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    static void write_text(const std::filesystem::path& path, const std::string& text)
    {
        std::ofstream(path) << text;
    }

    InvSourceEstimate makeTestStc(int nVerts = 5, int nTimes = 10)
    {
        VectorXi verts(nVerts);
        for (int i = 0; i < nVerts; ++i)
            verts(i) = i * 10;
        MatrixXd data = MatrixXd::Random(nVerts, nTimes);
        return InvSourceEstimate(data, verts, 0.1f, 0.001f);
    }

private slots:
    void testWriteCsv()
    {
        auto stc = makeTestStc();

        QTemporaryFile tmp;
        tmp.setAutoRemove(true);
        QVERIFY(tmp.open());
        const std::filesystem::path path = tmp.fileName().toStdString();
        tmp.close();

        QVERIFY(InvSourceEstimateIO::write_csv(stc, path));

        // File should exist and have content
        const std::string content = read_text(path);
        QVERIFY(!content.empty());
        QVERIFY(content.contains("time"));
    }

    void testCsvRoundTrip()
    {
        auto stc = makeTestStc(3, 8);

        QTemporaryFile tmp;
        tmp.setAutoRemove(true);
        QVERIFY(tmp.open());
        const std::filesystem::path path = tmp.fileName().toStdString();
        tmp.close();

        QVERIFY(InvSourceEstimateIO::write_csv(stc, path));

        auto loaded = InvSourceEstimateIO::read_csv(path);
        QVERIFY(!loaded.empty());
        QCOMPARE(loaded.data.rows(), stc.data.rows());
        QCOMPARE(loaded.data.cols(), stc.data.cols());

        // Vertex indices should match
        for (int i = 0; i < stc.vertices.size(); ++i) {
            QCOMPARE(loaded.vertices(i), stc.vertices(i));
        }

        // Data should be close (limited by text precision)
        QVERIFY((loaded.data - stc.data).norm() < 1e-5);
    }

    void testCsvRoundTripIsExact()
    {
        auto stc = makeTestStc(4, 6);
        stc.data(0, 0) = 1.0 / 3.0;
        stc.data(1, 2) = -2.5e-13;

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const std::filesystem::path path = tmp.filePath("exact.csv").toStdString();

        QVERIFY(InvSourceEstimateIO::write_csv(stc, path));
        const auto loaded = InvSourceEstimateIO::read_csv(path);
        QVERIFY(loaded.data == stc.data);
        QCOMPARE(loaded.tmin, stc.tmin);
    }

    void testCsvRefusesShortRow()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const std::filesystem::path path = tmp.filePath("short.csv").toStdString();
        write_text(path, "time,0,10\n0.1,1.0,2.0\n0.2,3.0\n0.3,5.0,6.0\n");

        QVERIFY(InvSourceEstimateIO::read_csv(path).empty());
    }

    void testCsvWithCustomDelimiter()
    {
        auto stc = makeTestStc(2, 4);

        QTemporaryFile tmp;
        tmp.setAutoRemove(true);
        QVERIFY(tmp.open());
        const std::filesystem::path path = tmp.fileName().toStdString();
        tmp.close();

        QVERIFY(InvSourceEstimateIO::write_csv(stc, path, '\t'));

        auto loaded = InvSourceEstimateIO::read_csv(path, '\t');
        QVERIFY(!loaded.empty());
        QCOMPARE(loaded.data.rows(), static_cast<Index>(2));
        QCOMPARE(loaded.data.cols(), static_cast<Index>(4));
    }

    void testWriteMatrix()
    {
        auto stc = makeTestStc(3, 5);

        QTemporaryFile tmp;
        tmp.setAutoRemove(true);
        QVERIFY(tmp.open());
        const std::filesystem::path path = tmp.fileName().toStdString();
        tmp.close();

        QVERIFY(InvSourceEstimateIO::write_matrix(stc, path));

        const std::string content = read_text(path);
        QVERIFY(!content.empty());
        // Should not contain "time" header
        QVERIFY(!content.contains("time"));
    }

    void testWriteEmptyStc()
    {
        InvSourceEstimate empty;
        QTemporaryFile tmp;
        tmp.setAutoRemove(true);
        QVERIFY(tmp.open());
        const std::filesystem::path path = tmp.fileName().toStdString();
        tmp.close();

        QVERIFY(!InvSourceEstimateIO::write_csv(empty, path));
        QVERIFY(!InvSourceEstimateIO::write_matrix(empty, path));
    }

    void testReadNonexistent()
    {
        auto stc = InvSourceEstimateIO::read_csv("/nonexistent/path.csv");
        QVERIFY(stc.empty());
    }

    void testCsvToleratesPaddingAndBlankLines()
    {
        // Padded fields, a trailing delimiter and blank lines do not change the values
        QTemporaryDir dir;
        const std::filesystem::path path = std::filesystem::path(dir.path().toStdU16String()) / "padded.csv";
        write_text(path, "time, 3, 7,\n\n 0.010 , 1.5 ,\t-2 ,\n0.020,2.5,-3\n\n");
        const InvSourceEstimate stc = InvSourceEstimateIO::read_csv(path);
        QCOMPARE(stc.vertices, (Eigen::VectorXi(2) << 3, 7).finished());
        QCOMPARE(stc.data, (Eigen::MatrixXd(2, 2) << 1.5, 2.5, -2.0, -3.0).finished());
        QCOMPARE(stc.tmin, 0.010f);
        QVERIFY(std::abs(stc.tstep - 0.010f) < 1e-7f);
    }

    void testCsvRejectsMalformedFiles()
    {
        QTemporaryDir dir;
        const std::filesystem::path base(dir.path().toStdU16String());
        const auto read = [&base](const char* name, const std::string& text) {
            write_text(base / name, text);
            return InvSourceEstimateIO::read_csv(base / name);
        };
        QVERIFY(read("nodelim.csv", "time\n0.0\n").empty());
        QVERIFY(read("words.csv", "time,a,b\n0.0,1,2\n").empty());
        QVERIFY(read("malformed.csv", "time,0,1\n0.0,1,x\n").empty());
        QVERIFY(read("header_only.csv", "time,0,1\n").empty());

        // Files that cannot be written
        const InvSourceEstimate stc(Eigen::MatrixXd::Ones(2, 2), (Eigen::VectorXi(2) << 0, 1).finished(), 0.0f, 0.001f);
        QVERIFY(!InvSourceEstimateIO::write_csv(stc, base / "missing" / "stc.csv"));
        QVERIFY(!InvSourceEstimateIO::write_matrix(stc, base / "missing" / "stc.txt"));
    }

    void testCsvPreservesTimingInfo()
    {
        VectorXi verts(2);
        verts << 5, 15;
        MatrixXd data = MatrixXd::Ones(2, 3);
        InvSourceEstimate stc(data, verts, 0.05f, 0.002f);

        QTemporaryFile tmp;
        tmp.setAutoRemove(true);
        QVERIFY(tmp.open());
        const std::filesystem::path path = tmp.fileName().toStdString();
        tmp.close();

        QVERIFY(InvSourceEstimateIO::write_csv(stc, path));
        auto loaded = InvSourceEstimateIO::read_csv(path);

        QVERIFY(std::abs(loaded.tmin - 0.05f) < 1e-4f);
        QVERIFY(std::abs(loaded.tstep - 0.002f) < 1e-4f);
    }

    void testMnePythonStcAndW()
    {
        // Reference values produced by mne-python SourceEstimate.save (make_stc_fixtures.py), ftype "stc" and "w".
        MatrixXd ref(7, 4);
        ref << 1.764052391052246, 0.40015721321105957, 0.978738009929657, 2.2408931255340576,
            1.8675580024719238, -0.9772778749465942, 0.9500884413719177, -0.15135720372200012,
            -0.10321885347366333, 0.4105985164642334, 0.14404356479644775, 1.4542734622955322,
            0.7610377073287964, 0.12167501449584961, 0.44386324286460876, 0.3336743414402008,
            1.4940791130065918, -0.2051582634449005, 0.3130677044391632, -0.8540957570075989,
            -2.5529897212982178, 0.653618574142456, 0.8644362092018127, -0.7421650290489197,
            2.269754648208618, -1.4543657302856445, 0.04575851559638977, -0.18718385696411133;
        VectorXi verts(7);
        verts << 3, 17, 42, 1000, 5, 99, 70000;
        const QString dir = QStringLiteral(MNE_STC_DATA_DIR);

        const InvSourceEstimate lh((dir + "/py-lh.stc").toStdU16String());
        const InvSourceEstimate rh((dir + "/py-rh.stc").toStdU16String());
        QCOMPARE(lh.vertices, verts.head(4));
        QCOMPARE(rh.vertices, verts.tail(3));
        QVERIFY((lh.data - ref.topRows(4)).cwiseAbs().maxCoeff() < 1e-6);
        QVERIFY((rh.data - ref.bottomRows(3)).cwiseAbs().maxCoeff() < 1e-6);
        QVERIFY(std::abs(lh.tmin + 0.1f) < 1e-7f);
        QVERIFY(std::abs(lh.tstep - 0.004f) < 1e-7f);
        QCOMPARE(static_cast<int>(lh.times.size()), 4);
        QVERIFY(std::abs(lh.times[3] + 0.088f) < 1e-6f);

        for (const QString& hemi : {QStringLiteral("lh"), QStringLiteral("rh")}) {
            const InvSourceEstimate w = InvSourceEstimate::read_w((dir + "/pyw-" + hemi + ".w").toStdU16String()).value();
            const int offset = hemi == "lh" ? 0 : 4;
            QCOMPARE(w.vertices, verts.segment(offset, w.vertices.size()));
            QVERIFY((w.data.col(0) - ref.col(0).segment(offset, w.vertices.size())).cwiseAbs().maxCoeff() < 1e-6);
        }

        // Files written by MNE-CPP must be byte-identical to mne-python's.
        QTemporaryDir tmp;
        auto bytes = [](const QString& path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        InvSourceEstimate both(ref, verts, -0.1f, 0.004f);
        QCOMPARE(both.write_hemisphere_pair(tmp.filePath("cpp").toStdU16String()).error().code, mne::ErrorCode::Format);
        both.nVerticesLh = 4;
        QVERIFY(both.write_hemisphere_pair(tmp.filePath("cpp-rh.stc").toStdU16String()));
        QCOMPARE(bytes(tmp.filePath("cpp-lh.stc")), bytes(dir + "/py-lh.stc"));
        QCOMPARE(bytes(tmp.filePath("cpp-rh.stc")), bytes(dir + "/py-rh.stc"));
        QVERIFY(InvSourceEstimate(ref.col(0).tail(3), verts.tail(3), 0.0f, 0.0f).write_w(tmp.filePath("cpp-rh.w").toStdU16String()));
        QCOMPARE(bytes(tmp.filePath("cpp-rh.w")), bytes(dir + "/pyw-rh.w"));

        InvSourceEstimate bad(ref, verts.head(4), 0.0f, 1.0f);
        bad.nVerticesLh = 2;
        QCOMPARE(bad.write_hemisphere_pair(tmp.filePath("bad").toStdU16String()).error().code, mne::ErrorCode::Format);
        QCOMPARE(InvSourceEstimate::read_w(tmp.filePath("missing.w").toStdU16String()).error().code, mne::ErrorCode::Io);
        QCOMPARE(InvSourceEstimate().write_w(tmp.filePath("empty.w").toStdU16String()).error().code, mne::ErrorCode::Format);
        QVERIFY(!QFile::exists(tmp.filePath("empty.w")));
        QCOMPARE(InvSourceEstimate::read(tmp.filePath("missing.stc").toStdU16String()).error().code, mne::ErrorCode::Io);

        // A file shorter than its header announces is rejected, not padded
        QFile cut(tmp.filePath("cut-lh.stc"));
        QVERIFY(cut.open(QIODevice::WriteOnly));
        cut.write(bytes(dir + "/py-lh.stc").chopped(4));
        cut.close();
        QCOMPARE(InvSourceEstimate::read(cut.fileName().toStdU16String()).error().code, mne::ErrorCode::Format);

        // Label lookup: by vertex and hemisphere (rh starts where vertex numbers drop), or by cluster id.
        FsLabel lhLabel;
        lhLabel.hemi = 0;
        lhLabel.vertices = VectorXi(3);
        lhLabel.vertices << 17, 42, 99;
        FsLabel rhLabel;
        rhLabel.hemi = 1;
        rhLabel.vertices = VectorXi(2);
        rhLabel.vertices << 70000, 3;
        VectorXi want(3);
        want << 1, 2, 6;
        QCOMPARE(both.indices_by_label(std::array{lhLabel, rhLabel}, false), want);
        lhLabel.label_id = 42;
        want.resize(1);
        want << 2;
        QCOMPARE(both.indices_by_label(std::span(&lhLabel, 1), true), want);
        QVERIFY(both.indices_by_label({}, false).size() == 0);
    }

    void testTruncatedStcAndWFiles()
    {
        // MNE-Python's files cut short: an .stc is tmin, tstep and the vertex count (12 bytes), 4 vertices of 4 bytes,
        // the time count (4 bytes) and the data; a .w file is 2 padding bytes, a 3-byte count and 7 bytes per vertex
        const QString dir = QStringLiteral(MNE_STC_DATA_DIR);
        QTemporaryDir tmp;
        const auto cut = [&tmp](const QString& source, const QString& name, qint64 size) {
            QFile in(source);
            QFile out(tmp.filePath(name));
            if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) {
                return std::filesystem::path();
            }
            out.write(in.read(size));
            return std::filesystem::path(out.fileName().toStdU16String());
        };
        const auto stcError = [&](qint64 size) {
            const auto stc = InvSourceEstimate::read(cut(dir + "/py-lh.stc", QString("cut%1-lh.stc").arg(size), size));
            return stc ? std::string() : std::string(stc.error().what());
        };
        QVERIFY(stcError(8).find("is not a source estimate") != std::string::npos);
        QVERIFY(stcError(20).find("ends inside its vertex list") != std::string::npos);
        QVERIFY(stcError(28).find("ends before its number of time points") != std::string::npos);

        const auto wError = [&](qint64 size) {
            const auto w = InvSourceEstimate::read_w(cut(dir + "/pyw-rh.w", QString("cut%1-rh.w").arg(size), size));
            return w ? std::string() : std::string(w.error().what());
        };
        QVERIFY(wError(4).find("is not a .w file") != std::string::npos);
        QVERIFY2(wError(15).find("ends after 1 of its 3 vertices") != std::string::npos, wError(15).c_str());

        // Files in a directory that does not exist cannot be written
        InvSourceEstimate stc(MatrixXd::Ones(3, 2), (VectorXi(3) << 1, 2, 3).finished(), 0.0f, 0.001f);
        stc.nVerticesLh = 2;
        const std::filesystem::path missing = std::filesystem::path(tmp.path().toStdU16String()) / "missing";
        QCOMPARE(stc.write(missing / "x-lh.stc").error().code, mne::ErrorCode::Io);
        QCOMPARE(stc.write_hemisphere_pair(missing / "x").error().code, mne::ErrorCode::Io);
        QCOMPARE(stc.write_w(missing / "x-lh.w").error().code, mne::ErrorCode::Io);
    }
};

QTEST_GUILESS_MAIN(TestSourceEstimateIO)
#include "test_source_estimate_io.moc"
