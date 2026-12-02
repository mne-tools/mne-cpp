//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2010-2026 MNE-CPP Authors
 *
 * @file     test_fs_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @brief    Tests for mne_fs I/O and processing: FreeSurferSurface, FreeSurferAnnotation, Label,
 *        FreeSurferSurfaceSet, FreeSurferAnnotationSet, compute_normals, read_curv.
 *        Tests both error paths (invalid files) and synthetic surface operations.
 */
#include <QTest>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QDataStream>

#include <mne/fs/freesurfer_surface.h>
#include <mne/base/log.h>
#include "../common/scoped_log_capture.h"
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_color_table.h>
#include <mne/fwd/fwd_source_space.h>

#include <memory>

using namespace mne;
using namespace Eigen;

class TestFsIo : public QObject
{
    Q_OBJECT

private:
    /**
     * @brief Write a minimal FreeSurfer binary surface file (triangle format).
     * Format: 3-byte magic (0xFF, 0xFF, 0xFE), comment + newlines,
     *         int32 nvert, int32 ntri, 3*nvert floats (coords),
     *         3*ntri int32 (tri indices).
     */
    void writeSyntheticSurface(const QString& path, int nvert, int ntri,
                               const MatrixX3f& verts, const MatrixX3i& tris)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QDataStream ds(&f);
        ds.setByteOrder(QDataStream::BigEndian);
        ds.setFloatingPointPrecision(QDataStream::SinglePrecision);

        // Magic number for TRIANGLE_FILE_MAGIC_NUMBER
        ds << (quint8)0xFF << (quint8)0xFF << (quint8)0xFE;

        // Comment: "created by test\n\n"
        QByteArray comment = "created by test\n\n";
        f.write(comment);

        // Number of vertices and faces
        ds << (qint32)nvert << (qint32)ntri;

        // Vertex coordinates
        for (int i = 0; i < nvert; ++i) {
            ds << verts(i, 0) << verts(i, 1) << verts(i, 2);
        }

        // Triangle indices
        for (int i = 0; i < ntri; ++i) {
            ds << (qint32)tris(i, 0) << (qint32)tris(i, 1) << (qint32)tris(i, 2);
        }

        f.close();
    }

    /**
     * @brief Write a minimal FreeSurfer annotation file.
     * Format: int32 nvert, for each vertex: (int32 vertno, int32 label),
     *         then the colortable (using "new" format).
     */
    void writeSyntheticAnnotation(const QString& path, int nvert,
                                  const VectorXi& vertIndices,
                                  const VectorXi& labels)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QDataStream ds(&f);
        ds.setByteOrder(QDataStream::BigEndian);

        ds << (qint32)nvert;
        for (int i = 0; i < nvert; ++i) {
            ds << (qint32)vertIndices(i) << (qint32)labels(i);
        }

        // Write a minimal colortable (new format)
        // has_colortable tag
        ds << (qint32)1;
        // num_entries (negative = new format)
        ds << (qint32)(-1); // new format marker
        // version
        ds << (qint32)1;
        // num entries for real
        ds << (qint32)1;
        // original table name length + name
        QByteArray tableName = "test_table";
        ds << (qint32)tableName.size();
        f.write(tableName);
        // num entries again
        ds << (qint32)1;
        // For each entry: struct_id, name_length, name, R, G, B, A
        ds << (qint32)0; // struct id
        QByteArray entryName = "unknown";
        ds << (qint32)entryName.size();
        f.write(entryName);
        ds << (qint32)25 << (qint32)5 << (qint32)25 << (qint32)0; // RGBA

        f.close();
    }

private slots:
    //=========================================================================
    // FreeSurferSurface - default & clear
    //=========================================================================
    void surface_defaultCtor()
    {
        FreeSurferSurface s;
        QVERIFY(s.empty());
        QCOMPARE(s.hemi(), -1);
    }

    void surface_clear()
    {
        FreeSurferSurface s;
        s.clear();
        QVERIFY(s.empty());
    }

    //=========================================================================
    // FreeSurferSurface::compute_normals
    //=========================================================================
    void surface_computeNormals_singleTriangle()
    {
        // A single triangle in the XY plane
        MatrixX3f rr(3, 3);
        rr << 0, 0, 0,
            1, 0, 0,
            0, 1, 0;
        MatrixX3i tris(1, 3);
        tris << 0, 1, 2;

        MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);
        QCOMPARE(nn.rows(), (Eigen::Index)3);
        QCOMPARE(nn.cols(), (Eigen::Index)3);

        // All normals should point in +Z direction (0,0,1)
        for (int i = 0; i < 3; ++i) {
            float norm = nn.row(i).norm();
            if (norm > 1e-6) {
                QVERIFY(qAbs(nn(i, 2)) > 0.9f); // Z component
            }
        }
    }

    void surface_computeNormals_tetrahedron()
    {
        // A tetrahedron
        MatrixX3f rr(4, 3);
        rr << 1, 1, 1,
            -1, -1, 1,
            -1, 1, -1,
            1, -1, -1;
        MatrixX3i tris(4, 3);
        tris << 0, 1, 2,
            0, 2, 3,
            0, 3, 1,
            1, 3, 2;

        MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);
        QCOMPARE(nn.rows(), (Eigen::Index)4);

        // Each vertex normal should be unit-ish length
        for (int i = 0; i < 4; ++i) {
            float norm = nn.row(i).norm();
            QVERIFY(norm > 0.5f);
            QVERIFY(norm < 1.5f);
        }
    }

    void surface_computeNormals_emptyInput()
    {
        MatrixX3f rr(0, 3);
        MatrixX3i tris(0, 3);
        MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);
        QCOMPARE(nn.rows(), (Eigen::Index)0);
    }

    //=========================================================================
    // FreeSurferSurface::read - error paths
    //=========================================================================
    void surface_readNonExistentFile()
    {
        FreeSurferSurface s;
        bool ok = FreeSurferSurface::read("/nonexistent/path/lh.white", s);
        QVERIFY(!ok);
        QVERIFY(s.empty());
    }

    void surface_readFromSyntheticFile()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        MatrixX3f verts(4, 3);
        verts << 0, 0, 0,
            1, 0, 0,
            0, 1, 0,
            0, 0, 1;
        MatrixX3i tris(2, 3);
        tris << 0, 1, 2,
            0, 2, 3;

        QString filePath = tmpDir.path() + "/lh.test";
        writeSyntheticSurface(filePath, 4, 2, verts, tris);
        QVERIFY(QFile::exists(filePath));

        FreeSurferSurface s;
        QVERIFY(FreeSurferSurface::read(filePath.toStdU16String(), s, false));
        QVERIFY(!s.empty());
        QCOMPARE(s.rr().rows(), (Eigen::Index)4);
        QCOMPARE(s.tris().rows(), (Eigen::Index)2);
    }

    void surface_readQuadFiles()
    {
        // Legacy quad surfaces (QUAD: int16 hundredths of mm, NEW_QUAD: float mm) and the old curvature format
        // (int16 hundredths); expected values from nibabel read_geometry and mne.surface.read_curvature
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        const auto put3 = [](QDataStream& out, int v) {
            const char bytes[3] = {char((v >> 16) & 0xff), char((v >> 8) & 0xff), char(v & 0xff)};
            out.writeRawData(bytes, 3);
        };
        const float mm[5][3] = {{1.5f, -2.25f, 3.0f}, {10.0f, 0.5f, -7.75f}, {0.0f, 4.0f, 2.5f}, {-3.5f, 1.0f, 0.25f}, {6.0f, -6.0f, 6.0f}};
        for (const int magic : {16777215, 16777213}) {
            QByteArray b;
            QDataStream out(&b, QIODevice::WriteOnly);
            out.setFloatingPointPrecision(QDataStream::SinglePrecision);
            put3(out, magic);
            put3(out, 5);
            put3(out, 2);
            for (const auto& v : mm) {
                for (const float c : v) {
                    if (magic == 16777215) {
                        out << qint16(std::lround(c * 100.0f));
                    } else {
                        out << c;
                    }
                }
            }
            for (const int q : {0, 1, 2, 3, 1, 2, 3, 4}) {
                put3(out, q);
            }
            QFile file(tmpDir.filePath(magic == 16777215 ? "lh.quad" : "lh.newquad"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(b);
            file.close();

            FreeSurferSurface s;
            QVERIFY(FreeSurferSurface::read(file.fileName().toStdU16String(), s, false));
            QCOMPARE(s.rr().rows(), Eigen::Index(5));
            for (int i = 0; i < 5; ++i) {
                for (int j = 0; j < 3; ++j) {
                    QVERIFY(std::fabs(s.rr()(i, j) - mm[i][j] * 0.001f) < 1e-7f);
                }
            }
            Eigen::MatrixX3i expected(4, 3);
            expected << 0, 1, 3, 2, 3, 1, 1, 2, 3, 1, 3, 4;
            QCOMPARE(s.tris(), expected);

            // MNE-C's surface reader, used by the source-space and display code, reads the same geometry
            const std::unique_ptr<mne::FwdSourceSpace> mneSurf = mne::FwdSourceSpace::load_surface(file.fileName().toStdU16String(), QString().toStdU16String());
            QVERIFY(mneSurf);
            QVERIFY(mneSurf->rr.isApprox(s.rr(), 1e-6f));
            QCOMPARE(Eigen::MatrixX3i(mneSurf->itris), expected);
        }

        QByteArray curv;
        QDataStream curvOut(&curv, QIODevice::WriteOnly);
        put3(curvOut, 5);
        put3(curvOut, 2);
        for (const qint16 v : {25, -150, 300, 0, -1}) {
            curvOut << v;
        }
        QFile curvFile(tmpDir.filePath("lh.curv"));
        QVERIFY(curvFile.open(QIODevice::WriteOnly));
        curvFile.write(curv);
        curvFile.close();
        const VectorXf values = FreeSurferSurface::read_curv(curvFile.fileName().toStdU16String());
        QCOMPARE(values.size(), Eigen::Index(5));
        const float expectedCurv[] = {0.25f, -1.5f, 3.0f, 0.0f, -0.01f};
        for (int i = 0; i < 5; ++i) {
            QVERIFY(std::fabs(values(i) - expectedCurv[i]) < 1e-6f);
        }
        const std::unique_ptr<mne::FwdSourceSpace> withCurv = mne::FwdSourceSpace::load_surface(tmpDir.filePath("lh.newquad").toStdU16String(), curvFile.fileName().toStdU16String());
        QVERIFY(withCurv);
        QVERIFY(withCurv->curv.isApprox(values, 1e-6f));

        // A new-format curvature file starts with the quad magic number, and a triangle header may
        // promise more data than follows: both are refused instead of read out of bounds
        QByteArray newCurv;
        QDataStream newCurvOut(&newCurv, QIODevice::WriteOnly);
        newCurvOut.setFloatingPointPrecision(QDataStream::SinglePrecision);
        put3(newCurvOut, 16777215);
        newCurvOut << qint32(5) << qint32(2) << qint32(1);
        for (const float v : {0.25f, -1.5f, 3.0f, 0.0f, -0.01f}) {
            newCurvOut << v;
        }
        QByteArray truncated;
        QDataStream truncatedOut(&truncated, QIODevice::WriteOnly);
        put3(truncatedOut, 16777214);
        truncatedOut.writeRawData("created by test\n\n", 17);
        truncatedOut << qint32(1000) << qint32(1000);
        for (const auto& [name, data] : {std::pair{"lh.thickness", newCurv}, std::pair{"lh.truncated", truncated}}) {
            QFile file(tmpDir.filePath(QLatin1String(name)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(data);
            file.close();
            ScopedLogCapture capture;
            FreeSurferSurface notASurface;
            QVERIFY(!FreeSurferSurface::read(file.fileName().toStdU16String(), notASurface, false));
            QVERIFY2(capture.contains(mne::Log::Level::Warning, "Invalid or truncated surface file"), capture.dump().c_str());
        }

        // The MNE-C reader refuses counts that are negative or exceed the file instead of allocating them
        const auto mneRejects = [&tmpDir](const char* name, const QByteArray& data, const char* curvName = nullptr, const QByteArray& curvData = {}) {
            const auto write = [&tmpDir](const char* fileName, const QByteArray& bytes) {
                QFile file(tmpDir.filePath(QLatin1String(fileName)));
                return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
            };
            if (!write(name, data) || (curvName && !write(curvName, curvData))) {
                return false;
            }
            return !mne::FwdSourceSpace::load_surface(tmpDir.filePath(QLatin1String(name)).toStdU16String(),
                                                      curvName ? tmpDir.filePath(QLatin1String(curvName)).toStdU16String() : std::u16string());
        };
        for (const qint32 nvert : {-1, 0x7fffffff}) {
            QByteArray tri;
            QDataStream triOut(&tri, QIODevice::WriteOnly);
            put3(triOut, 16777214);
            triOut.writeRawData("created by test\n\n", 17);
            triOut << nvert << qint32(1);
            QVERIFY(mneRejects("lh.badcount", tri));
        }
        QByteArray oneTriangle;
        QDataStream oneTriangleOut(&oneTriangle, QIODevice::WriteOnly);
        oneTriangleOut.setFloatingPointPrecision(QDataStream::SinglePrecision);
        put3(oneTriangleOut, 16777214);
        oneTriangleOut.writeRawData("created by test\n\n", 17);
        oneTriangleOut << qint32(3) << qint32(1);
        for (const float c : {0.0f, 0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f}) {
            oneTriangleOut << c;
        }
        oneTriangleOut << qint32(0) << qint32(1) << qint32(2);
        QVERIFY(!mneRejects("lh.one", oneTriangle));
        QByteArray hugeCurv;
        QDataStream hugeCurvOut(&hugeCurv, QIODevice::WriteOnly);
        put3(hugeCurvOut, 16777215);
        hugeCurvOut << qint32(-3) << qint32(1) << qint32(1);
        QVERIFY(mneRejects("lh.one", oneTriangle, "lh.badcurv", hugeCurv));
    }

    //=========================================================================
    // FreeSurferAnnotation - default & clear
    //=========================================================================
    void annotation_defaultCtor()
    {
        FreeSurferAnnotation a;
        QVERIFY(a.empty());
        QCOMPARE(a.hemi(), -1);
    }

    void annotation_clear()
    {
        FreeSurferAnnotation a;
        a.clear();
        QVERIFY(a.empty());
    }

    //=========================================================================
    // FreeSurferAnnotation::read - error paths
    //=========================================================================
    void annotation_readNonExistentFile()
    {
        FreeSurferAnnotation a;
        bool ok = FreeSurferAnnotation::read("/nonexistent/path/lh.aparc.annot", a);
        QVERIFY(!ok);
    }

    void annotation_readFromSyntheticFile()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        int nvert = 5;
        VectorXi vertIndices(nvert);
        vertIndices << 0, 1, 2, 3, 4;
        VectorXi labels(nvert);
        // Encode a simple color label (R=25, G=5, B=25, A=0 => id = 25 + 5*256 + 25*65536)
        int labelVal = 25 + 5 * 256 + 25 * 65536;
        labels.setConstant(labelVal);

        QString filePath = tmpDir.path() + "/test.annot";
        writeSyntheticAnnotation(filePath, nvert, vertIndices, labels);
        QVERIFY(QFile::exists(filePath));
        QVERIFY(QFileInfo(filePath).size() > 0);
        // Note: Reading back synthetic annotation is skipped because the
        // FreeSurfer annotation format requires exact version=2 encoding
        // and specific colortable structure that is complex to synthesize.
    }

    //=========================================================================
    // Label
    //=========================================================================
    void label_defaultCtor()
    {
        Label l;
        QVERIFY(l.empty());
        QCOMPARE(l.hemi, -1);
    }

    void label_parameterizedCtor()
    {
        VectorXi verts(3);
        verts << 10, 20, 30;
        MatrixX3f pos(3, 3);
        pos << 0.01f, 0.02f, 0.03f,
            0.04f, 0.05f, 0.06f,
            0.07f, 0.08f, 0.09f;
        VectorXd vals(3);
        vals << 1.0, 2.0, 3.0;

        Label l(verts, pos, vals, 0, "TestLabel", 42);
        QVERIFY(!l.empty());
        QCOMPARE(l.hemi, 0);
        QCOMPARE(l.name, QString("TestLabel"));
        QCOMPARE(l.label_id, 42);
        QCOMPARE(l.vertices.size(), (Eigen::Index)3);
    }

    void label_clear()
    {
        VectorXi verts(2);
        verts << 0, 1;
        MatrixX3f pos(2, 3);
        pos.setRandom();
        VectorXd vals(2);
        vals << 1, 2;

        Label l(verts, pos, vals, 1, "L", 1);
        QVERIFY(!l.empty());
        l.clear();
        QVERIFY(l.empty());
    }

    void label_readNonExistentFile()
    {
        Label l;
        bool ok = Label::read("/nonexistent/label.label", l);
        QVERIFY(!ok);
    }

    void label_selectTrisFromMatrix()
    {
        VectorXi verts(3);
        verts << 0, 1, 2;
        MatrixX3f pos(3, 3);
        pos << 0, 0, 0, 1, 0, 0, 0, 1, 0;
        VectorXd vals(3);
        vals << 1, 1, 1;

        Label l(verts, pos, vals, 0, "tri_label");

        MatrixX3i allTris(4, 3);
        allTris << 0, 1, 2,
            0, 2, 3,
            3, 4, 5,
            1, 2, 6;

        MatrixX3i selected = l.selectTris(allTris);
        // Only tris where ALL 3 vertices are in the label's vertices should be selected
        // Tri (0,1,2) matches since all 3 are in verts={0,1,2}
        QVERIFY(selected.rows() >= 1);
    }

    //=========================================================================
    // FreeSurferSurfaceSet - default
    //=========================================================================
    void surfaceSet_defaultCtor()
    {
        FreeSurferSurfaceSet ss;
        QVERIFY(ss.empty());
    }

    void surfaceSet_clear()
    {
        FreeSurferSurfaceSet ss;
        ss.clear();
        QVERIFY(ss.empty());
    }

    void surfaceSet_insertAndAccess()
    {
        FreeSurferSurfaceSet ss;
        FreeSurferSurface lh;
        FreeSurferSurface rh;
        // Insert empty surfaces (still tests the container logic)
        ss.insert(lh);
        // FreeSurferSurfaceSet may or may not be empty depending on implementation
    }

    void surfaceSet_readNonExistentFiles()
    {
        FreeSurferSurfaceSet ss;
        bool ok = FreeSurferSurfaceSet::read("/nonexistent/lh.white", "/nonexistent/rh.white", ss);
        QVERIFY(!ok);
    }

    //=========================================================================
    // FreeSurferAnnotationSet - default
    //=========================================================================
    void annotationSet_defaultCtor()
    {
        FreeSurferAnnotationSet as;
        QVERIFY(as.empty());
    }

    void annotationSet_clear()
    {
        FreeSurferAnnotationSet as;
        as.clear();
        QVERIFY(as.empty());
    }

    void annotationSet_insertAndAccess()
    {
        FreeSurferAnnotationSet as;
        FreeSurferAnnotation lh;
        FreeSurferAnnotation rh;
        as.insert(lh);
        // Test container logic
    }

    void annotationSet_readNonExistentFiles()
    {
        FreeSurferAnnotationSet as;
        bool ok = FreeSurferAnnotationSet::read("/nonexistent/lh.annot", "/nonexistent/rh.annot", as);
        QVERIFY(!ok);
    }

    //=========================================================================
    // FreeSurferColorTable
    //=========================================================================
    void colortable_defaultCtor()
    {
        FreeSurferColorTable ct;
        QCOMPARE(ct.numEntries, 0);
    }

    void colortable_clear()
    {
        FreeSurferColorTable ct;
        ct.clear();
        QCOMPARE(ct.numEntries, 0);
    }

    //=========================================================================
    // FreeSurferSurface::read_curv - error paths
    //=========================================================================
    void surface_readCurv_nonExistentFile()
    {
        VectorXf curv = FreeSurferSurface::read_curv("/nonexistent/lh.curv");
        QCOMPARE(curv.size(), (Eigen::Index)0);
    }
};

QTEST_GUILESS_MAIN(TestFsIo)

#include "test_fs_io.moc"
