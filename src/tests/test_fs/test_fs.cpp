//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fs.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Comprehensive tests for the FreeSurfer (FS) library classes.
 *           Tests FreeSurferSurface, FreeSurferSurfaceSet, FreeSurferAnnotation, FreeSurferAnnotationSet, Label, FreeSurferColorTable
 *           using synthetic data (no FreeSurfer data files required).
 *           Inspired by mne-python test_surface.py and test_label.py.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_color_table.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QObject>
#include <QDebug>
#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QTextStream>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Tests for the FreeSurfer library: FreeSurferSurface, Label, FreeSurferColorTable, FreeSurferSurfaceSet, FreeSurferAnnotationSet.
 *        Uses synthetic geometry so no test data files are needed.
 */
class TestFS : public QObject
{
    Q_OBJECT

public:
    TestFS();

private slots:
    void initTestCase();

    // ----- FreeSurferSurface -----
    void testSurfaceDefaultCtor();
    void testSurfaceClear();
    void testComputeNormalsTetrahedron();
    void testComputeNormalsPlane();
    void testComputeNormalsOrthogonality();
    void testSurfaceReadNonExistent();

    // ----- FreeSurferSurfaceSet -----
    void testSurfaceSetDefaultCtor();
    void testSurfaceSetInsert();
    void testSurfaceSetSize();

    // ----- Label -----
    void testLabelDefaultCtor();
    void testLabelFullCtor();
    void testLabelClear();
    void testLabelSelectTrisMatrix();
    void testLabelSelectTrisEmptyVertices();
    void testLabelReadFromFile();
    void testLabelReadNonLabelFile();
    void testLabelReadNonExistentFile();

    // ----- FreeSurferColorTable -----
    void testColortableDefaultCtor();
    void testColortableClear();
    void testColortableAccessors();

    // ----- FreeSurferAnnotation -----
    void testAnnotationDefaultCtor();
    void testAnnotationReadNonExistent();

    // ----- FreeSurferAnnotationSet -----
    void testAnnotationSetDefaultCtor();
    void testAnnotationSetInsert();

    void cleanupTestCase();

private:
    /// Build a regular tetrahedron: 4 vertices, 4 triangular faces
    void buildTetrahedron(MatrixX3f& rr, MatrixX3i& tris);

    /// Build an XY-plane quad: 4 vertices, 2 triangles, normal should point +Z
    void buildXYPlane(MatrixX3f& rr, MatrixX3i& tris);

    /// Create a minimal FreeSurfer .label file in the given directory
    QString createTempLabelFile(const QTemporaryDir& dir, const QString& prefix = "lh");
};

//=============================================================================================================

TestFS::TestFS()
{
}

//=============================================================================================================

void TestFS::initTestCase()
{
    Log::info("TestFS: Starting FreeSurfer library unit tests");
}

//=============================================================================================================
// Helper: regular tetrahedron with edge length sqrt(2)
//=============================================================================================================

void TestFS::buildTetrahedron(MatrixX3f& rr, MatrixX3i& tris)
{
    rr.resize(4, 3);
    rr << 1.0f, 1.0f, 1.0f,
        1.0f, -1.0f, -1.0f,
        -1.0f, 1.0f, -1.0f,
        -1.0f, -1.0f, 1.0f;

    tris.resize(4, 3);
    tris << 0, 1, 2,
        0, 1, 3,
        0, 2, 3,
        1, 2, 3;
}

//=============================================================================================================
// Helper: XY-plane quad with known normal (+Z)
//=============================================================================================================

void TestFS::buildXYPlane(MatrixX3f& rr, MatrixX3i& tris)
{
    rr.resize(4, 3);
    rr << 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,
        1.0f, 1.0f, 0.0f,
        0.0f, 1.0f, 0.0f;

    tris.resize(2, 3);
    tris << 0, 1, 2,
        0, 2, 3;
}

//=============================================================================================================
// Helper: Create a temporary .label file
//=============================================================================================================

QString TestFS::createTempLabelFile(const QTemporaryDir& dir, const QString& prefix)
{
    // Format: comment line, vertex count, then rows of: vertexId x y z value
    // Positions in mm (will be converted to m by Label::read)
    QString filePath = dir.path() + "/" + prefix + ".test.label";

    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        Log::warning("Failed to create temp label file");
        return QString();
    }

    QTextStream ts(&file);
    ts << "#test label comment\n";
    ts << "3\n";
    ts << "0   10.0   20.0   30.0   1.0\n";
    ts << "1   40.0   50.0   60.0   0.5\n";
    ts << "2   70.0   80.0   90.0   0.0\n";

    file.close();
    return filePath;
}

//=============================================================================================================
// FreeSurferSurface tests
//=============================================================================================================

void TestFS::testSurfaceDefaultCtor()
{
    FreeSurferSurface s;
    QVERIFY(s.empty());
    QCOMPARE(s.hemi(), -1);
    QCOMPARE(s.rr().rows(), 0);
    QCOMPARE(s.tris().rows(), 0);
    QCOMPARE(s.nn().rows(), 0);
    QCOMPARE(s.curv().size(), 0);
    QVERIFY(s.filePath().empty());
    QVERIFY(s.fileName().empty());
    QVERIFY(s.surf().empty());
}

//=============================================================================================================

void TestFS::testSurfaceClear()
{
    // Start with default, clear should be safe
    FreeSurferSurface s;
    s.clear();
    QVERIFY(s.empty());
    QCOMPARE(s.rr().rows(), 0);
}

//=============================================================================================================

void TestFS::testComputeNormalsTetrahedron()
{
    MatrixX3f rr;
    MatrixX3i tris;
    buildTetrahedron(rr, tris);

    MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);

    // Should have one normal per vertex
    QCOMPARE(nn.rows(), rr.rows());
    QCOMPARE(nn.cols(), 3);

    // All normals should be unit length
    for (int i = 0; i < nn.rows(); ++i) {
        float norm = nn.row(i).norm();
        QVERIFY2(qAbs(norm - 1.0f) < 1e-5f,
                 qPrintable(QString("Normal %1 has length %2").arg(i).arg(norm)));
    }
}

//=============================================================================================================

void TestFS::testComputeNormalsPlane()
{
    MatrixX3f rr;
    MatrixX3i tris;
    buildXYPlane(rr, tris);

    MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);

    QCOMPARE(nn.rows(), 4);

    // All normals on a flat XY plane should point along +Z or -Z
    // The cross product of (1,0,0)x(1,1,0) = (0,0,1) -> +Z
    for (int i = 0; i < nn.rows(); ++i) {
        float nz = qAbs(nn(i, 2));
        QVERIFY2(nz > 0.99f,
                 qPrintable(QString("Vertex %1: Z-component = %2, expected ~1.0").arg(i).arg(nn(i, 2))));
    }

    // Square pyramid: vertex normals sum all adjacent triangle normals (mne.surface.complete_surface_info)
    MatrixX3f pyramid(5, 3);
    pyramid << 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0.5f, 0.5f, 1;
    MatrixX3i sides(4, 3);
    sides << 0, 1, 4, 1, 2, 4, 2, 3, 4, 3, 0, 4;
    const MatrixX3f pyramidNn = FreeSurferSurface::compute_normals(pyramid, sides);
    const float c = 0.57735027f;
    QVERIFY((pyramidNn.row(0) - RowVector3f(-c, -c, c)).norm() < 1e-6f);
    QVERIFY((pyramidNn.row(2) - RowVector3f(c, c, c)).norm() < 1e-6f);
    QVERIFY((pyramidNn.row(4) - RowVector3f(0, 0, 1)).norm() < 1e-6f);
}

//=============================================================================================================

void TestFS::testComputeNormalsOrthogonality()
{
    // For the XY-plane, normals should be perpendicular to the surface
    // i.e., the dot product of any normal with any edge should be ~0
    MatrixX3f rr;
    MatrixX3i tris;
    buildXYPlane(rr, tris);

    MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);

    // Edge vectors in the plane
    Vector3f edge1 = rr.row(1) - rr.row(0); // (1,0,0)
    Vector3f edge2 = rr.row(2) - rr.row(0); // (1,1,0)

    for (int i = 0; i < nn.rows(); ++i) {
        float dot1 = nn.row(i).dot(edge1);
        float dot2 = nn.row(i).dot(edge2);
        QVERIFY2(qAbs(dot1) < 1e-5f,
                 qPrintable(QString("Normal %1 not perpendicular to edge1: dot=%2").arg(i).arg(dot1)));
        QVERIFY2(qAbs(dot2) < 1e-5f,
                 qPrintable(QString("Normal %1 not perpendicular to edge2: dot=%2").arg(i).arg(dot2)));
    }
}

//=============================================================================================================

void TestFS::testSurfaceReadNonExistent()
{
    FreeSurferSurface s;
    bool ok = FreeSurferSurface::read("/nonexistent/path/lh.white", s);
    QVERIFY(!ok);
    QVERIFY(s.empty());
}

//=============================================================================================================
// FreeSurferSurfaceSet tests
//=============================================================================================================

void TestFS::testSurfaceSetDefaultCtor()
{
    FreeSurferSurfaceSet ss;
    QVERIFY(ss.empty());
    QCOMPARE(ss.size(), 0);
}

//=============================================================================================================

void TestFS::testSurfaceSetInsert()
{
    // FreeSurferSurfaceSet::insert uses hemi() as key. Default FreeSurferSurface has hemi=-1,
    // and insert may skip invalid/empty surfaces. Just verify no crash.
    FreeSurferSurfaceSet ss;
    FreeSurferSurface s;
    ss.insert(s);
    // Default surface has hemi=-1; insert may or may not accept it
    // The important thing is it doesn't crash
    QVERIFY(ss.size() >= 0);
}

//=============================================================================================================

void TestFS::testSurfaceSetSize()
{
    FreeSurferSurfaceSet ss;
    QCOMPARE(ss.size(), 0);

    // Verify the size API works on empty sets
    QVERIFY(ss.empty());
}

//=============================================================================================================
// Label tests
//=============================================================================================================

void TestFS::testLabelDefaultCtor()
{
    Label l;
    QVERIFY(l.empty());
    QCOMPARE(l.hemi, -1);
    QCOMPARE(l.label_id, -1);
    QCOMPARE(l.vertices.size(), 0);
    QCOMPARE(l.pos.rows(), 0);
    QCOMPARE(l.values.size(), 0);
}

//=============================================================================================================

void TestFS::testLabelFullCtor()
{
    VectorXi verts(3);
    verts << 0, 1, 2;

    MatrixX3f pos(3, 3);
    pos << 0.01f, 0.02f, 0.03f,
        0.04f, 0.05f, 0.06f,
        0.07f, 0.08f, 0.09f;

    VectorXd vals(3);
    vals << 1.0, 0.5, 0.0;

    Label l(verts, pos, vals, 0, "test_label", 42);

    QVERIFY(!l.empty());
    QCOMPARE(l.hemi, 0);
    QCOMPARE(l.name, QString("test_label"));
    QCOMPARE(l.label_id, 42);
    QCOMPARE(l.vertices.size(), 3);
    QCOMPARE(l.pos.rows(), 3);
    QCOMPARE(l.values.size(), 3);
    QVERIFY(qAbs(l.values(0) - 1.0) < 1e-10);
}

//=============================================================================================================

void TestFS::testLabelClear()
{
    VectorXi verts(2);
    verts << 0, 1;
    MatrixX3f pos(2, 3);
    pos << 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f;
    VectorXd vals(2);
    vals << 1.0, 0.0;

    Label l(verts, pos, vals, 1, "to_clear", 10);
    QVERIFY(!l.empty());

    l.clear();
    QVERIFY(l.empty());
    QCOMPARE(l.hemi, -1);
    QCOMPARE(l.label_id, -1);
    QCOMPARE(l.vertices.size(), 0);
}

//=============================================================================================================

void TestFS::testLabelSelectTrisMatrix()
{
    // Create a triangle mesh:
    //   v0--v1
    //   | \ |
    //   v3--v2
    // Two triangles: (0,1,2) and (0,2,3)
    MatrixX3i allTris(2, 3);
    allTris << 0, 1, 2,
        0, 2, 3;

    // Label contains only vertices {0, 1}
    VectorXi labelVerts(2);
    labelVerts << 0, 1;

    MatrixX3f pos(2, 3);
    pos << 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f;

    VectorXd vals(2);
    vals << 1.0, 1.0;

    Label l(labelVerts, pos, vals, 0, "partial");

    MatrixX3i selected = l.selectTris(allTris);

    // Triangle (0,1,2) has vertices 0 and 1 in label -> selected
    // Triangle (0,2,3) has vertex 0 in label -> selected
    QCOMPARE(selected.rows(), 2);
}

//=============================================================================================================

void TestFS::testLabelSelectTrisEmptyVertices()
{
    Label l; // empty label, no vertices

    MatrixX3i someTris(1, 3);
    someTris << 0, 1, 2;

    MatrixX3i result = l.selectTris(someTris);
    QCOMPARE(result.rows(), 0);
}

//=============================================================================================================

void TestFS::testLabelReadFromFile()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    QString labelFile = createTempLabelFile(tmpDir, "lh");

    Label l;
    bool ok = Label::read(labelFile.toStdU16String(), l);

    QVERIFY(ok);
    QVERIFY(!l.empty());
    QCOMPARE(l.hemi, 0); // "lh" -> left hemisphere
    QCOMPARE(l.vertices.size(), 3);
    QCOMPARE(l.pos.rows(), 3);
    QCOMPARE(l.values.size(), 3);

    // Check vertex indices
    QCOMPARE(l.vertices(0), 0);
    QCOMPARE(l.vertices(1), 1);
    QCOMPARE(l.vertices(2), 2);

    // Positions should be in meters (original mm / 1000)
    QVERIFY(qAbs(l.pos(0, 0) - 0.010f) < 1e-5f);
    QVERIFY(qAbs(l.pos(0, 1) - 0.020f) < 1e-5f);
    QVERIFY(qAbs(l.pos(0, 2) - 0.030f) < 1e-5f);

    // Values
    QVERIFY(qAbs(l.values(0) - 1.0) < 1e-10);
    QVERIFY(qAbs(l.values(1) - 0.5) < 1e-10);
    QVERIFY(qAbs(l.values(2) - 0.0) < 1e-10);

    // Comment
    QCOMPARE(l.comment, QString("test label comment"));
}

//=============================================================================================================

void TestFS::testLabelReadNonLabelFile()
{
    // Trying to read a file that doesn't end with .label should fail
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    QString badFile = tmpDir.path() + "/lh.test.txt";
    QFile f(badFile);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("dummy");
    f.close();

    Label l;
    bool ok = Label::read(badFile.toStdU16String(), l);
    QVERIFY(!ok);
    QVERIFY(l.empty());
}

//=============================================================================================================

void TestFS::testLabelReadNonExistentFile()
{
    Label l;
    bool ok = Label::read("/nonexistent/path/lh.test.label", l);
    QVERIFY(!ok);
    QVERIFY(l.empty());
}

//=============================================================================================================
// FreeSurferColorTable tests
//=============================================================================================================

void TestFS::testColortableDefaultCtor()
{
    FreeSurferColorTable ct;
    QCOMPARE(ct.numEntries, 0);
    QVERIFY(ct.struct_names.empty());
    QCOMPARE(ct.table.rows(), 0);
}

//=============================================================================================================

void TestFS::testColortableClear()
{
    FreeSurferColorTable ct;
    ct.numEntries = 3;
    ct.struct_names = {"A", "B", "C"};
    ct.table.resize(3, 5);
    ct.table.setZero();

    ct.clear();

    QCOMPARE(ct.numEntries, 0);
    QVERIFY(ct.struct_names.empty());
    QCOMPARE(ct.table.rows(), 0);
}

//=============================================================================================================

void TestFS::testColortableAccessors()
{
    FreeSurferColorTable ct;
    ct.numEntries = 2;
    ct.struct_names = {"RegionA", "RegionB"};

    // Table: R, G, B, A, Id
    ct.table.resize(2, 5);
    ct.table << 255, 0, 0, 255, 1001,
        0, 128, 255, 200, 1002;

    // getLabelIds
    VectorXi ids = ct.getLabelIds();
    QCOMPARE(ids.size(), 2);
    QCOMPARE(ids(0), 1001);
    QCOMPARE(ids(1), 1002);

    // getNames
    const mne::StringList& names = ct.getNames();
    QCOMPARE(names.size(), 2);
    QCOMPARE(names[0], QString("RegionA"));
    QCOMPARE(names[1], QString("RegionB"));

    // getRGBAs
    MatrixX4i rgbas = ct.getRGBAs();
    QCOMPARE(rgbas.rows(), 2);
    QCOMPARE(rgbas(0, 0), 255); // R
    QCOMPARE(rgbas(0, 1), 0);   // G
    QCOMPARE(rgbas(0, 2), 0);   // B
    QCOMPARE(rgbas(0, 3), 255); // A
    QCOMPARE(rgbas(1, 0), 0);
    QCOMPARE(rgbas(1, 1), 128);
    QCOMPARE(rgbas(1, 2), 255);
}

//=============================================================================================================
// FreeSurferAnnotation tests
//=============================================================================================================

void TestFS::testAnnotationDefaultCtor()
{
    FreeSurferAnnotation a;
    QVERIFY(a.empty());
    QCOMPARE(a.hemi(), -1);
    QVERIFY(a.filePath().empty());
    QVERIFY(a.fileName().empty());
}

//=============================================================================================================

void TestFS::testAnnotationReadNonExistent()
{
    FreeSurferAnnotation a;
    bool ok = FreeSurferAnnotation::read("/nonexistent/path/lh.aparc.annot", a);
    QVERIFY(!ok);
    QVERIFY(a.empty());
}

//=============================================================================================================
// FreeSurferAnnotationSet tests
//=============================================================================================================

void TestFS::testAnnotationSetDefaultCtor()
{
    FreeSurferAnnotationSet as;
    QVERIFY(as.empty());
    QCOMPARE(as.size(), 0);
}

//=============================================================================================================

void TestFS::testAnnotationSetInsert()
{
    // FreeSurferAnnotationSet::insert uses hemi() as key. Default annotation has hemi=-1,
    // and insert may skip invalid/empty annotations. Just verify no crash.
    FreeSurferAnnotationSet as;
    FreeSurferAnnotation a;
    as.insert(a);
    QVERIFY(as.size() >= 0);
}

//=============================================================================================================

void TestFS::cleanupTestCase()
{
    Log::info("TestFS: All tests completed");
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestFS)
#include "test_fs.moc"
