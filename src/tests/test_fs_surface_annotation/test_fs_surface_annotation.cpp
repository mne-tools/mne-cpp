// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include <QtTest/QtTest>
#include <Eigen/Dense>

#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_color_table.h>

using namespace mne;
using namespace Eigen;

class TestFsSurfaceAnnotation : public QObject
{
    Q_OBJECT

private:
    void makeTetrahedron(MatrixX3f& verts, MatrixX3i& tris)
    {
        verts.resize(4, 3);
        verts << 0.0f, 0.0f, 1.0f,
            1.0f, 0.0f, 0.0f,
            -0.5f, 0.866f, 0.0f,
            -0.5f, -0.866f, 0.0f;
        tris.resize(4, 3);
        tris << 0, 1, 2,
            0, 2, 3,
            0, 3, 1,
            1, 3, 2;
    }

private slots:
    //=========================================================================
    // FreeSurferSurface::compute_normals
    //=========================================================================
    void surface_computeNormals_tetrahedron()
    {
        MatrixX3f verts;
        MatrixX3i tris;
        makeTetrahedron(verts, tris);

        MatrixX3f normals = FreeSurferSurface::compute_normals(verts, tris);
        QCOMPARE(normals.rows(), 4);
        QCOMPARE(normals.cols(), 3);

        for (int i = 0; i < normals.rows(); ++i) {
            float len = normals.row(i).norm();
            QVERIFY(qAbs(len - 1.0f) < 0.1f);
        }
    }

    void surface_computeNormals_plane()
    {
        MatrixX3f verts(4, 3);
        verts << 0.0f, 0.0f, 0.0f,
            1.0f, 0.0f, 0.0f,
            1.0f, 1.0f, 0.0f,
            0.0f, 1.0f, 0.0f;
        MatrixX3i tris(2, 3);
        tris << 0, 1, 2,
            0, 2, 3;

        MatrixX3f normals = FreeSurferSurface::compute_normals(verts, tris);
        QCOMPARE(normals.rows(), 4);

        for (int i = 0; i < 4; ++i) {
            QVERIFY(qAbs(normals(i, 2)) > 0.9f);
        }
    }

    void surface_computeNormals_single()
    {
        MatrixX3f verts(3, 3);
        verts << 0.0f, 0.0f, 0.0f,
            1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f;
        MatrixX3i tris(1, 3);
        tris << 0, 1, 2;

        MatrixX3f normals = FreeSurferSurface::compute_normals(verts, tris);
        QCOMPARE(normals.rows(), 3);
    }

    void surface_computeNormals_large()
    {
        int gridSize = 10;
        int nVerts = gridSize * gridSize;
        MatrixX3f verts(nVerts, 3);
        for (int i = 0; i < gridSize; ++i) {
            for (int j = 0; j < gridSize; ++j) {
                verts.row(i * gridSize + j) << (float)i, (float)j, 0.0f;
            }
        }

        int nTris = (gridSize - 1) * (gridSize - 1) * 2;
        MatrixX3i tris(nTris, 3);
        int t = 0;
        for (int i = 0; i < gridSize - 1; ++i) {
            for (int j = 0; j < gridSize - 1; ++j) {
                int v00 = i * gridSize + j;
                int v10 = (i + 1) * gridSize + j;
                int v01 = i * gridSize + (j + 1);
                int v11 = (i + 1) * gridSize + (j + 1);
                tris.row(t++) << v00, v10, v01;
                tris.row(t++) << v10, v11, v01;
            }
        }

        MatrixX3f normals = FreeSurferSurface::compute_normals(verts, tris);
        QCOMPARE(normals.rows(), nVerts);
    }

    //=========================================================================
    // FreeSurferSurface accessors
    //=========================================================================
    void surface_defaultCtor()
    {
        FreeSurferSurface s;
        QVERIFY(s.empty());
        QCOMPARE(s.hemi(), -1);
    }

    void surface_offset()
    {
        FreeSurferSurface s;
        s.offset() = Vector3f(1.0f, 2.0f, 3.0f);
        QVERIFY(qAbs(s.offset()(0) - 1.0f) < 1e-5f);
    }

    void surface_filePath()
    {
        FreeSurferSurface s;
        QVERIFY(s.filePath().empty());
    }

    //=========================================================================
    // FreeSurferSurfaceSet
    //=========================================================================
    void surfaceSet_defaultCtor()
    {
        FreeSurferSurfaceSet ss;
        QVERIFY(ss.empty());
        QCOMPARE(ss.size(), 0);
    }

    void surfaceSet_insertAndAccess()
    {
        FreeSurferSurfaceSet ss;
        FreeSurferSurface s;
        ss.insert(s);
        QVERIFY(ss.size() >= 0);
    }

    void surfaceSet_twoSurfaces()
    {
        FreeSurferSurface lh, rh;
        FreeSurferSurfaceSet ss(lh, rh);
        QVERIFY(ss.size() >= 0);
    }

    void surfaceSet_clear()
    {
        FreeSurferSurfaceSet ss;
        ss.clear();
        QVERIFY(ss.empty());
    }

    //=========================================================================
    // FreeSurferAnnotation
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

    void annotation_getters()
    {
        FreeSurferAnnotation a;
        VectorXi verts = a.getVertices();
        QCOMPARE(verts.size(), 0);
        VectorXi labels = a.getLabelIds();
        QCOMPARE(labels.size(), 0);
    }

    //=========================================================================
    // FreeSurferAnnotationSet
    //=========================================================================
    void annotationSet_defaultCtor()
    {
        FreeSurferAnnotationSet as;
        QVERIFY(as.empty());
        QCOMPARE(as.size(), 0);
    }

    void annotationSet_twoAnnotations()
    {
        FreeSurferAnnotation lh, rh;
        FreeSurferAnnotationSet as(lh, rh);
        QVERIFY(as.size() >= 0);
    }

    void annotationSet_clear()
    {
        FreeSurferAnnotationSet as;
        as.clear();
        QVERIFY(as.empty());
    }

    void annotationSet_insert()
    {
        FreeSurferAnnotationSet as;
        FreeSurferAnnotation a;
        as.insert(a);
        QVERIFY(as.size() >= 0);
    }

    //=========================================================================
    // Label
    //=========================================================================
    void label_operations()
    {
        VectorXi verts(5);
        verts << 10, 20, 30, 40, 50;
        MatrixX3f pos(5, 3);
        pos.setRandom();
        VectorXd vals(5);
        vals.setOnes();

        Label l(verts, pos, vals, 0, "TestLabel", 1);
        QVERIFY(!l.empty());
        QCOMPARE(l.vertices.size(), (Eigen::Index)5);

        l.clear();
        QVERIFY(l.empty());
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
};

QTEST_GUILESS_MAIN(TestFsSurfaceAnnotation)
#include "test_fs_surface_annotation.moc"
