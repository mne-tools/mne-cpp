//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_sensor_field_mapper.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     August, 2026
 * @brief    Data-free tests for SensorFieldMapper utilities and state.
 */

#include <mne/viz/brain/sensorfieldmapper.h>

#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/dig_point.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/backends/qt/services/qtconversions.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_trans_io.h>

#include <Eigen/Core>

#include <QtTest>

#include <cmath>

using namespace Eigen;
using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

namespace
{

DigPoint makeDigPoint(int kind, const Vector3f& position, int coordFrame = FIFFV_COORD_HEAD)
{
    DigPoint point;
    point.kind = kind;
    point.coord_frame = coordFrame;
    point.r[0] = position.x();
    point.r[1] = position.y();
    point.r[2] = position.z();
    return point;
}

} // namespace

class TestSensorFieldMapper : public QObject
{
    Q_OBJECT

private slots:
    void defaultsAndBaseline();
    void unloadedAndSurfaceLookup();
    void contourStep_data();
    void contourStep();
    void sphereFit();
    void fieldMapsMatchPython();
    void fieldMapsInMriFrame();
};

void TestSensorFieldMapper::defaultsAndBaseline()
{
    SensorFieldMapper mapper;
    QVERIFY(!mapper.isLoaded());
    QCOMPARE(mapper.timePoint(), 0);
    QVERIFY(!mapper.megFieldMapOnHead());
    QCOMPARE(mapper.colormap(), std::string("MNE"));
    QVERIFY(!mapper.hasMappingFor(Evoked()));

    mapper.setTimePoint(2);
    mapper.setMegFieldMapOnHead(true);
    mapper.setColormap("RdBu_r");
    QCOMPARE(mapper.timePoint(), 2);
    QVERIFY(mapper.megFieldMapOnHead());
    QCOMPARE(mapper.colormap(), std::string("RdBu_r"));

    Evoked evoked;
    evoked.nave = 1;
    evoked.data.resize(1, 3);
    evoked.data << 1.0, 3.0, 8.0;
    evoked.times.resize(3);
    evoked.times << -0.1f, 0.0f, 0.1f;
    evoked.baseline = qMakePair(0.0f, 0.0f);

    mapper.setEvoked(evoked);
    QVERIFY(mapper.isLoaded());
    QVERIFY(std::abs(mapper.evoked().data(0, 0) + 1.0) < 1.0e-12);
    QVERIFY(std::abs(mapper.evoked().data(0, 1) - 1.0) < 1.0e-12);
    QVERIFY(std::abs(mapper.evoked().data(0, 2) - 6.0) < 1.0e-12);

    std::map<std::string, std::shared_ptr<BrainSurface>> surfaces;
    QVERIFY(!mapper.buildMapping(surfaces, mne::Transform(), false));
}

void TestSensorFieldMapper::unloadedAndSurfaceLookup()
{
    SensorFieldMapper mapper;
    Evoked emptyEvoked;
    mapper.setEvoked(emptyEvoked);
    QVERIFY(!mapper.isLoaded());
    QVERIFY(!mapper.buildMapping({}, mne::Transform(), false));
    mapper.computeNormRange();

    std::map<std::string, std::shared_ptr<BrainSurface>> surfaces;
    QCOMPARE(SensorFieldMapper::findHeadSurfaceKey(surfaces), std::string());
    QCOMPARE(SensorFieldMapper::findHelmetSurfaceKey(surfaces), std::string());

    surfaces.insert_or_assign("bem_outer_skin", nullptr);
    surfaces.insert_or_assign("bem_head", nullptr);
    surfaces.insert_or_assign("sens_surface_meg", nullptr);
    QCOMPARE(SensorFieldMapper::findHeadSurfaceKey(surfaces), std::string("bem_head"));
    QCOMPARE(SensorFieldMapper::findHelmetSurfaceKey(surfaces), std::string("sens_surface_meg"));

    surfaces.erase("bem_head");
    QCOMPARE(SensorFieldMapper::findHeadSurfaceKey(surfaces), std::string("bem_outer_skin"));

    Evoked loadedEvoked;
    loadedEvoked.nave = 1;
    loadedEvoked.data = MatrixXd::Ones(1, 1);
    loadedEvoked.times = RowVectorXf::Zero(1);
    mapper.setEvoked(loadedEvoked);
    QVERIFY(mapper.isLoaded());
    mapper.apply(surfaces, SubView(), {});
}

void TestSensorFieldMapper::contourStep_data()
{
    QTest::addColumn<float>("minimum");
    QTest::addColumn<float>("maximum");
    QTest::addColumn<int>("ticks");
    QTest::addColumn<float>("expected");

    QTest::newRow("no ticks") << 0.0f << 1.0f << 0 << 0.0f;
    QTest::newRow("reversed") << 2.0f << 1.0f << 5 << 0.0f;
    QTest::newRow("unit") << 0.0f << 10.0f << 10 << 1.0f;
    QTest::newRow("two") << 0.0f << 20.0f << 10 << 2.0f;
    QTest::newRow("five") << 0.0f << 50.0f << 10 << 5.0f;
    QTest::newRow("ten") << 0.0f << 100.0f << 10 << 10.0f;
    QTest::newRow("milliscale") << 0.0f << 0.05f << 10 << 0.01f;
}

void TestSensorFieldMapper::contourStep()
{
    QFETCH(float, minimum);
    QFETCH(float, maximum);
    QFETCH(int, ticks);
    QFETCH(float, expected);

    QCOMPARE(SensorFieldMapper::contourStep(minimum, maximum, ticks), expected);
}

void TestSensorFieldMapper::sphereFit()
{
    Info emptyInfo;
    float radius = -1.0f;
    const Vector3f fallback = SensorFieldMapper::fitSphereOrigin(emptyInfo, &radius);
    QVERIFY((fallback - Vector3f(0.0f, 0.0f, 0.04f)).norm() < 1.0e-7f);
    QCOMPARE(radius, 0.0f);

    const Vector3f center(0.01f, -0.02f, 0.03f);
    constexpr float expectedRadius = 0.09f;
    const Vector3f offsets[] = {
        Vector3f(expectedRadius, 0.0f, 0.0f),
        Vector3f(-expectedRadius, 0.0f, 0.0f),
        Vector3f(0.0f, expectedRadius, 0.0f),
        Vector3f(0.0f, -expectedRadius, 0.0f),
        Vector3f(0.0f, 0.0f, expectedRadius),
        Vector3f(0.0f, 0.0f, -expectedRadius)};

    Info info;
    for (int i = 0; i < 6; ++i) {
        const int kind = i < 3 ? FIFFV_POINT_EXTRA : FIFFV_POINT_EEG;
        info.dig.push_back(makeDigPoint(kind, center + offsets[i]));
    }
    info.dig.push_back(makeDigPoint(FIFFV_POINT_EXTRA, Vector3f(1.0f, 1.0f, -1.0f)));
    info.dig.push_back(makeDigPoint(FIFFV_POINT_EXTRA, Vector3f(2.0f, 2.0f, 2.0f), FIFFV_COORD_MRI));

    const Vector3f fittedCenter = SensorFieldMapper::fitSphereOrigin(info, &radius);
    QVERIFY((fittedCenter - center).norm() < 1.0e-5f);
    QVERIFY(std::abs(radius - expectedRadius) < 1.0e-5f);

    // Sample head shape: mne.bem.fit_sphere_to_headshape(info, units="m") gives these values
    const Raw raw = read_raw_fif((QCoreApplication::applicationDirPath() + QStringLiteral("/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif")).toStdString()).value();
    const Vector3f sampleCenter = SensorFieldMapper::fitSphereOrigin(raw.info, &radius);
    QVERIFY((sampleCenter - Vector3f(-0.004151959f, 0.016358261f, 0.051831485f)).norm() < 1.0e-6f);
    QVERIFY(std::abs(radius - 0.091177324f) < 1.0e-6f);
}

void TestSensorFieldMapper::fieldMapsMatchPython()
{
    const Evoked evoked = read_evoked((QCoreApplication::applicationDirPath() + QStringLiteral("/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif")).toStdU16String(), 0).value();
    QVERIFY(!evoked.empty());

    // Six scalp points in head coordinates as the "bem_head" surface
    MatrixX3f rr(6, 3);
    rr << 0.09f, 0.0f, 0.04f, -0.09f, 0.0f, 0.04f, 0.0f, 0.09f, 0.04f, 0.0f, -0.09f, 0.04f, 0.0f, 0.0f, 0.13f, 0.05f, 0.05f, 0.1f;
    MatrixX3i tris(4, 3);
    tris << 0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4;
    auto head = std::make_shared<BrainSurface>();
    head->createFromData(rr, tris, to_color(QColor(Qt::gray)));
    std::map<std::string, std::shared_ptr<BrainSurface>> surfaces{{"bem_head", head}};

    SensorFieldMapper mapper;
    mapper.setEvoked(evoked);
    QVERIFY(mapper.buildMapping(surfaces, mne::Transform(), false));
    QCOMPARE(mapper.eegSurfaceKey(), std::string("bem_head"));
    QVERIFY(mapper.eegMapping());
    QCOMPARE(mapper.eegPick().size(), 59);
    QVERIFY(mapper.hasMappingFor(evoked));

    // MNE-Python 1.x: _make_surface_mapping(info, surf, "eeg", origin="auto")["data"] @ data[picks, t]
    // at t = 0.1 s (sample 180)
    const int t = 180;
    QVERIFY(std::abs(evoked.times(t) - 0.0998976f) < 1e-6f);
    VectorXf meas(mapper.eegPick().size());
    for (int i = 0; i < meas.size(); ++i) {
        meas(i) = static_cast<float>(evoked.data(mapper.eegPick()(i), t));
    }
    const VectorXf mapped = *mapper.eegMapping() * meas;
    VectorXf expected(6);
    expected << -1.0463417311e-06f, 5.7346837125e-06f, -2.0194538723e-06f, 1.4068666640e-05f, 1.0317352023e-07f,
        -1.6840728269e-05f;
    QVERIFY2((mapped - expected).cwiseAbs().maxCoeff() < 1e-3f * expected.cwiseAbs().maxCoeff(),
             qPrintable(QStringLiteral("max diff %1").arg((mapped - expected).cwiseAbs().maxCoeff())));

    // Applying it colours the surface and shows the EEG contour lines; hiding the map hides them again
    const uint32_t plain = head->colorsRef()[5];
    SubView view;
    view.visibility.eegFieldMap = true;
    view.visibility.eegFieldContours = true;
    mapper.setTimePoint(t);
    mapper.apply(surfaces, view, {});
    QVERIFY(head->colorsRef()[5] != plain);
    QVERIFY(surfaces.contains("sens_contour_eeg_neg"));
    QVERIFY(surfaces.at("sens_contour_eeg_neg")->isVisible());
    view.visibility.eegFieldMap = false;
    mapper.apply(surfaces, view, {});
    QVERIFY(!surfaces.at("sens_contour_eeg_neg")->isVisible());

    // MEG onto six helmet points in head coordinates with outward normals, against
    // _make_surface_mapping(info, surf, "meg", origin="auto") at the same time
    MatrixX3f helmetRr(6, 3);
    helmetRr << 0.10f, 0.0f, 0.06f, -0.10f, 0.0f, 0.06f, 0.0f, 0.11f, 0.05f, 0.0f, -0.10f, 0.06f, 0.0f, 0.0f, 0.14f, 0.06f,
        0.06f, 0.11f;
    const MatrixX3f helmetNn = helmetRr.rowwise().normalized();
    auto helmet = std::make_shared<BrainSurface>();
    helmet->createFromData(helmetRr, helmetNn, tris, to_color(QColor(Qt::gray)));
    surfaces.insert_or_assign("sens_surface_meg", helmet);
    QVERIFY(mapper.buildMapping(surfaces, mne::Transform(), false));
    QCOMPARE(mapper.megSurfaceKey(), std::string("sens_surface_meg"));
    QCOMPARE(mapper.megPick().size(), 305);
    VectorXf megMeas(mapper.megPick().size());
    for (int i = 0; i < megMeas.size(); ++i) {
        megMeas(i) = static_cast<float>(evoked.data(mapper.megPick()(i), t));
    }
    const VectorXf megMapped = *mapper.megMapping() * megMeas;
    VectorXf megExpected(6);
    megExpected << 1.1461128036e-13f, -7.0567743396e-13f, 1.1252682584e-12f, -5.5736826601e-14f, 2.7243013520e-13f,
        2.0390137358e-13f;
    QVERIFY2((megMapped - megExpected).cwiseAbs().maxCoeff() < 1e-3f * megExpected.cwiseAbs().maxCoeff(),
             qPrintable(QStringLiteral("max diff %1").arg((megMapped - megExpected).cwiseAbs().maxCoeff())));
}

void TestSensorFieldMapper::fieldMapsInMriFrame()
{
    // The brain view shows the head, the helmet and the sensors in MRI coordinates: mapped there with the head to MRI
    // transform, a field is the same as mapped in head coordinates, on the helmet and on the head, MEG and EEG
    const QString data = QCoreApplication::applicationDirPath() + QStringLiteral("/../resources/data/mne-cpp-test-data/MEG/sample/");
    const Evoked evoked = read_evoked((data + QStringLiteral("sample_audvis-ave.fif")).toStdU16String(), 0).value();
    const auto headMri = read_trans((data + QStringLiteral("all-trans.fif")).toStdU16String(), FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    QVERIFY(headMri.has_value());
    QVERIFY(headMri->trans.col(3).head<3>().norm() > 0.01f);

    MatrixX3f headRr(6, 3);
    headRr << 0.09f, 0.0f, 0.04f, -0.09f, 0.0f, 0.04f, 0.0f, 0.09f, 0.04f, 0.0f, -0.09f, 0.04f, 0.0f, 0.0f, 0.13f, 0.05f, 0.05f, 0.1f;
    MatrixX3f helmetRr(6, 3);
    helmetRr << 0.10f, 0.0f, 0.06f, -0.10f, 0.0f, 0.06f, 0.0f, 0.11f, 0.05f, 0.0f, -0.10f, 0.06f, 0.0f, 0.0f, 0.14f, 0.06f, 0.06f, 0.11f;
    MatrixX3i tris(4, 3);
    tris << 0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4;
    const auto toMri = [&headMri](const MatrixX3f& rr) {
        return MatrixX3f((rr.rowwise().homogeneous() * headMri->trans.transpose()).leftCols<3>());
    };
    const Matrix3f rotation = headMri->trans.topLeftCorner<3, 3>();
    const auto surfacesIn = [&](bool mri) {
        auto head = std::make_shared<BrainSurface>();
        head->createFromData(mri ? toMri(headRr) : headRr, tris, to_color(QColor(Qt::gray)));
        auto helmet = std::make_shared<BrainSurface>();
        const MatrixX3f helmetNn = helmetRr.rowwise().normalized();
        helmet->createFromData(mri ? toMri(helmetRr) : helmetRr, mri ? MatrixX3f(helmetNn * rotation.transpose()) : helmetNn, tris, to_color(QColor(Qt::gray)));
        return std::map<std::string, std::shared_ptr<BrainSurface>>{{"bem_head", head}, {"sens_surface_meg", helmet}};
    };

    const int t = 180;
    const auto mapped = [&](const std::shared_ptr<Eigen::MatrixXf>& mapping, const VectorXi& pick) {
        VectorXf meas(pick.size());
        for (int i = 0; i < meas.size(); ++i) {
            meas(i) = static_cast<float>(evoked.data(pick(i), t));
        }
        return VectorXf(*mapping * meas);
    };
    for (const bool onHead : {false, true}) {
        SensorFieldMapper inHead;
        inHead.setEvoked(evoked);
        inHead.setMegFieldMapOnHead(onHead);
        QVERIFY(inHead.buildMapping(surfacesIn(false), mne::Transform(), false));
        SensorFieldMapper inMri;
        inMri.setEvoked(evoked);
        inMri.setMegFieldMapOnHead(onHead);
        QVERIFY(inMri.buildMapping(surfacesIn(true), *headMri, true));
        QCOMPARE(inMri.megSurfaceKey(), std::string(onHead ? "bem_head" : "sens_surface_meg"));

        const VectorXf megHead = mapped(inHead.megMapping(), inHead.megPick());
        const VectorXf megMri = mapped(inMri.megMapping(), inMri.megPick());
        QVERIFY2((megMri - megHead).cwiseAbs().maxCoeff() < 1e-3f * megHead.cwiseAbs().maxCoeff(),
                 qPrintable(QStringLiteral("MEG on the %1: max diff %2 of %3").arg(onHead ? "head" : "helmet").arg((megMri - megHead).cwiseAbs().maxCoeff()).arg(megHead.cwiseAbs().maxCoeff())));
        const VectorXf eegHead = mapped(inHead.eegMapping(), inHead.eegPick());
        const VectorXf eegMri = mapped(inMri.eegMapping(), inMri.eegPick());
        QVERIFY2((eegMri - eegHead).cwiseAbs().maxCoeff() < 1e-3f * eegHead.cwiseAbs().maxCoeff(),
                 qPrintable(QStringLiteral("EEG: max diff %1").arg((eegMri - eegHead).cwiseAbs().maxCoeff())));
    }
}

QTEST_GUILESS_MAIN(TestSensorFieldMapper)
#include "test_sensor_field_mapper.moc"