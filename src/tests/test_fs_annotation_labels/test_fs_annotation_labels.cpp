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
#include <mne/fs/label_utils.h>
#include <mne/fs/freesurfer_color_table.h>

using namespace mne;
using namespace Eigen;

class TestFsAnnotationLabels : public QObject
{
    Q_OBJECT

private slots:
    //=========================================================================
    // Label
    //=========================================================================
    void label_defaultCtor()
    {
        Label l;
        QVERIFY(l.empty());
        QCOMPARE(l.hemi, -1);
    }

    void label_paramCtor()
    {
        VectorXi verts(3);
        verts << 0, 1, 2;
        MatrixX3f pos(3, 3);
        pos << 0, 0, 0, 1, 0, 0, 0, 1, 0;
        VectorXd vals = VectorXd::Ones(3);

        Label l(verts, pos, vals, 0, "test-lh", 42);
        QVERIFY(!l.empty());
        QCOMPARE(l.hemi, 0);
        QCOMPARE(l.name, QString("test-lh"));
        QCOMPARE(l.label_id, 42);
        QCOMPARE(l.vertices.size(), (Eigen::Index)3);
    }

    void label_clear()
    {
        VectorXi verts(2);
        verts << 0, 1;
        MatrixX3f pos(2, 3);
        pos << 0, 0, 0, 1, 0, 0;
        VectorXd vals = VectorXd::Ones(2);

        Label l(verts, pos, vals, 0, "test", 1);
        QVERIFY(!l.empty());
        l.clear();
        QVERIFY(l.empty());
    }

    void label_selectTrisMatrix()
    {
        // Create label with vertices {0, 2}
        VectorXi verts(2);
        verts << 0, 2;
        MatrixX3f pos(2, 3);
        pos << 0, 0, 0, 0, 1, 0;
        VectorXd vals = VectorXd::Ones(2);
        Label l(verts, pos, vals, 0, "test", 1);

        // triangles: only tri(0,1,2) contains both label vertices
        MatrixX3i tris(2, 3);
        tris << 0, 1, 2,
            3, 4, 5;

        MatrixX3i sel = l.selectTris(tris);
        // At least one triangle should be selected (0,1,2 includes vertex 0 and 2)
        QVERIFY(sel.rows() >= 1);
    }

    //=========================================================================
    // FreeSurferSurface - synthetic data
    //=========================================================================
    void surface_defaultCtor()
    {
        FreeSurferSurface s;
        QVERIFY(s.empty());
        QCOMPARE(s.hemi(), -1);
    }

    void surface_computeNormals()
    {
        // Simple triangle: three vertices, one triangle
        MatrixX3f rr(3, 3);
        rr << 0, 0, 0,
            1, 0, 0,
            0, 1, 0;
        MatrixX3i tris(1, 3);
        tris << 0, 1, 2;

        MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);
        QCOMPARE(nn.rows(), (Eigen::Index)3);
        QCOMPARE(nn.cols(), (Eigen::Index)3);

        // All normals for this flat triangle should be roughly (0,0,1)
        for (int i = 0; i < 3; ++i) {
            QVERIFY(std::abs(nn(i, 2)) > 0.9f);
        }
    }

    void surface_computeNormals_quad()
    {
        // Two triangles forming a quad
        MatrixX3f rr(4, 3);
        rr << 0, 0, 0,
            1, 0, 0,
            1, 1, 0,
            0, 1, 0;
        MatrixX3i tris(2, 3);
        tris << 0, 1, 2,
            0, 2, 3;

        MatrixX3f nn = FreeSurferSurface::compute_normals(rr, tris);
        QCOMPARE(nn.rows(), (Eigen::Index)4);
        // All normals should point in Z direction
        for (int i = 0; i < 4; ++i) {
            QVERIFY(std::abs(nn(i, 2)) > 0.9f);
        }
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
        FreeSurferSurface s;
        // An empty surface has hemi == -1, so insert will skip it
        FreeSurferSurfaceSet ss;
        ss.insert(s);
        // Should still be empty because the surface is empty/invalid
        QCOMPARE(ss.size(), 0);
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

    void annotation_getters()
    {
        FreeSurferAnnotation a;
        VectorXi& verts = a.getVertices();
        QCOMPARE(verts.size(), (Eigen::Index)0);

        VectorXi& labels = a.getLabelIds();
        QCOMPARE(labels.size(), (Eigen::Index)0);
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

    void annotationSet_insertEmpty()
    {
        FreeSurferAnnotationSet as;
        FreeSurferAnnotation a; // empty
        as.insert(a);
        // Should remain empty because the annotation is empty
        QCOMPARE(as.size(), 0);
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
        ct.numEntries = 10;
        ct.clear();
        QCOMPARE(ct.numEntries, 0);
    }

    //=========================================================================
    // FreeSurferAnnotation::toLabels with synthetic data
    //=========================================================================
    void annotation_toLabels_emptyAnnotation()
    {
        FreeSurferAnnotation a;
        FreeSurferSurface s;
        std::vector<Label> labels;
        std::vector<RowVector4i> rgbas;

        QVERIFY(!a.toLabels(s, labels, rgbas));
        QVERIFY(labels.empty());
    }

    //=========================================================================
    // FreeSurferSurface - file based (QSKIP if not available)
    //=========================================================================
    void surface_readFile()
    {
        QString testData = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/surf/lh.white";
        if (!QFileInfo::exists(testData)) {
            QSKIP("Test data not available");
        }
        FreeSurferSurface s(testData.toStdU16String());
        QVERIFY(!s.empty());
        QVERIFY(s.rr().rows() > 0);
        QVERIFY(s.tris().rows() > 0);
    }

    void annotation_readFile()
    {
        QString testData = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/label/lh.aparc.annot";
        if (!QFileInfo::exists(testData)) {
            QSKIP("Test data not available");
        }
        FreeSurferAnnotation a(testData.toStdU16String());
        QVERIFY(!a.empty());
    }

    //=========================================================================
    // FreeSurferSurface combined: read + toLabels
    //=========================================================================
    void annotation_toLabels_withFile()
    {
        QString surfFile = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/surf/lh.white";
        QString annotFile = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/label/lh.aparc.annot";
        if (!QFileInfo::exists(surfFile) || !QFileInfo::exists(annotFile)) {
            QSKIP("Test data not available");
        }

        FreeSurferSurface surf(surfFile.toStdU16String());
        FreeSurferAnnotation annot(annotFile.toStdU16String());

        std::vector<Label> labels;
        std::vector<RowVector4i> rgbas;
        bool ok = annot.toLabels(surf, labels, rgbas);
        QVERIFY(ok);
        QCOMPARE(labels.size(), rgbas.size());

        // Reference values produced by mne.read_labels_from_annot("sample", "aparc", hemi="lh", surf_name="white"):
        // 34 labels sorted by name, values all 1, positions in metres
        QCOMPARE(labels.size(), 34);
        QCOMPARE(labels.front().name, QStringLiteral("bankssts-lh"));
        QCOMPARE(labels.front().vertices.size(), Eigen::Index(1604));
        QCOMPARE(labels.front().vertices.head(3), Eigen::Vector3i(44200, 44201, 44210));
        QVERIFY((labels.front().pos.row(0).cast<double>() - Eigen::RowVector3d(-0.04911366, -0.04209778, 0.02796338)).norm() < 1e-6);
        QCOMPARE(rgbas.front(), RowVector4i(25, 100, 40, 0));
        QCOMPARE(labels.back().name, QStringLiteral("transversetemporal-lh"));
        QCOMPARE(labels.back().vertices.size(), Eigen::Index(770));
        const auto st = std::find_if(labels.cbegin(), labels.cend(), [](const Label& l) { return l.name == QStringLiteral("superiortemporal-lh"); });
        QVERIFY(st != labels.cend());
        QCOMPARE(st->vertices.size(), Eigen::Index(5433));
        QCOMPARE(st->vertices.cast<qint64>().sum(), qint64(511158088));
        QVERIFY(st->values.isOnes());
        for (int k = 1; k < std::ssize(labels); ++k) {
            QVERIFY2(labels[k - 1].name < labels[k].name, labels[k].name.c_str());
        }
    }

    //=========================================================================
    // LabelUtils::splitLabel vs mne.Label.split("contiguous")
    //=========================================================================
    void labelUtils_splitContiguous()
    {
        const QString surfFile = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/surf/lh.white";
        FreeSurferSurface surf(surfFile.toStdU16String());
        QVERIFY(!surf.empty());
        // First rings around vertices 10 and 50000 plus the lone vertex 100000
        const QList<QList<int>> parts{{48768, 48782, 48794, 49980, 50000, 50001, 50018, 51392, 51393, 51412},
                                      {6, 7, 10, 11, 14, 15, 143, 150},
                                      {100000}};
        QList<int> all;
        for (const QList<int>& part : parts) {
            all << part;
        }
        std::sort(all.begin(), all.end());
        Eigen::VectorXi vertices(all.size());
        Eigen::VectorXd values(all.size());
        Eigen::MatrixX3f pos(all.size(), 3);
        for (int k = 0; k < all.size(); ++k) {
            vertices[k] = all[k];
            values[k] = 1.0 + 0.001 * all[k];
            pos.row(k) = surf.rr().row(all[k]) * 2.0f; // not the surface positions: they must be kept
        }
        const Label label(vertices, pos, values, 0, "V1-lh");

        // mne: components by descending size, named <name>_div<i>-lh, vertices sorted, values and pos kept
        const std::vector<Label> split = LabelUtils::splitLabel(label, surf);
        QCOMPARE(split.size(), 3);
        for (int k = 0; k < 3; ++k) {
            QCOMPARE(split[k].name, QStringLiteral("V1_div%1-lh").arg(k + 1));
            QCOMPARE(split[k].vertices.size(), Eigen::Index(parts[k].size()));
            for (int j = 0; j < parts[k].size(); ++j) {
                QCOMPARE(split[k].vertices[j], parts[k][j]);
                QCOMPARE(split[k].values[j], 1.0 + 0.001 * parts[k][j]);
                QCOMPARE(split[k].pos.row(j), RowVector3f(surf.rr().row(parts[k][j]) * 2.0f));
            }
        }
    }

    //=========================================================================
    // LabelUtils::growCircularLabel vs mne.grow_labels
    //=========================================================================
    void labelUtils_growCircular_data()
    {
        // Reference values produced by mne.label._verts_within_dist(mesh_dist(tris, rr), seeds, extent) on this
        // lh.white, the core of mne.grow_labels(..., surface="white") (mne 1.11): vertex count, first and last
        // vertices, sum of the (int mm) label values.
        QTest::addColumn<QVector<int>>("seeds");
        QTest::addColumn<double>("extent");
        QTest::addColumn<int>("count");
        QTest::addColumn<QVector<int>>("head");
        QTest::addColumn<QVector<int>>("tail");
        QTest::addColumn<double>("valueSum");
        QTest::newRow("one seed, 4.5 mm") << QVector<int>{1000} << 4.5 << 98 << QVector<int>{74, 83, 215, 216, 217}
                                          << QVector<int>{2398, 2399, 2408} << 236.0;
        QTest::newRow("two seeds, 2.5 mm") << QVector<int>{1000, 50000} << 2.5 << 62 << QVector<int>{242, 250, 251, 575, 589}
                                           << QVector<int>{52795, 52796, 52818} << 62.0;
    }

    void labelUtils_growCircular()
    {
        QFETCH(QVector<int>, seeds);
        QFETCH(double, extent);
        QFETCH(int, count);
        QFETCH(QVector<int>, head);
        QFETCH(QVector<int>, tail);
        QFETCH(double, valueSum);

        const FreeSurferSurface surf((QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/surf/lh.white").toStdU16String());
        QVERIFY(!surf.empty());
        const Label label = LabelUtils::growCircularLabel(surf, seeds, extent, 0, "seed");
        QCOMPARE(static_cast<int>(label.vertices.size()), count);
        for (int i = 0; i < head.size(); ++i)
            QCOMPARE(label.vertices[i], head[i]);
        for (int i = 0; i < tail.size(); ++i)
            QCOMPARE(label.vertices[count - tail.size() + i], tail[i]);
        QCOMPARE(label.values.sum(), valueSum);
        QCOMPARE(label.name, QString("seed-lh"));
        QCOMPARE(label.pos.row(0), surf.rr().row(head[0]));
    }
};

QTEST_GUILESS_MAIN(TestFsAnnotationLabels)
#include "test_fs_annotation_labels.moc"
