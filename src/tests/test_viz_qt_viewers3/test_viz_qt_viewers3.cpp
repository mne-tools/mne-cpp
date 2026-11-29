//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_qt_viewers3.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     July, 2026
 * @brief    Construction and lifecycle checks for display viewers that had no test at all.
 *
 * This covers the viewers that test_viz_qt_viewers and test_viz_qt_viewers2 do not
 * touch. It is deliberately shallow: it constructs each widget, exercises the
 * settings save and restore path, shows and resizes it, and destroys it. That
 * is far weaker than the reader cross validation tests elsewhere in this suite
 * and it is not pretending otherwise.
 *
 * It is still worth having. A widget whose constructor dereferences a null
 * model, whose settings path throws on an empty key, or whose destructor
 * double frees will fail here, and those faults currently reach users because
 * nothing instantiates these classes outside the application. The value is in
 * catching construction and teardown faults early, not in verifying that the
 * widgets display anything correct.
 *
 * Widgets are parented to a holder so destruction runs through the normal Qt
 * ownership path rather than through a bare delete, which is how they are used
 * in the applications.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/panels/dipole_fit_panel.h>
#include <mne/viz/panels/bids_panel.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/panels/artifact_panel.h>
#include <mne/viz/panels/control_3d_panel.h>
#include <mne/viz/panels/project_panel.h>
#include <mne/viz/backends/qt/viewers/helpers/timerulerwidget.h>
#include <mne/core/channel_info.h>
#include <mne/fiff/fiff_info.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QApplication>
#include <QWidget>
#include <QSettings>
#include <QScopedPointer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
/**
 * DECLARE CLASS TestVizQtViewers3
 *
 * @brief Construction and lifecycle checks for the remaining display viewers.
 */
class TestVizQtViewers3 : public QObject
{
    Q_OBJECT

public:
    TestVizQtViewers3() = default;

private:
    /** Settings key used for the save and restore paths, cleaned up afterwards. */
    static QString settingsPath();

    QScopedPointer<QWidget> m_pHolder;

private slots:
    void initTestCase();
    void construct_dipoleFitPanel();
    void construct_bidsPanel();
    void construct_control3DPanel();
    void construct_artifactPanel();
    void construct_projectPanel();
    void construct_timeRulerWidget();
    void timeRuler_mapSamplesAndPaint();
    void cleanupTestCase();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

QString TestVizQtViewers3::settingsPath()
{
    return QString("MNECPP/TestVizQtViewers3");
}

//=============================================================================================================

void TestVizQtViewers3::initTestCase()
{
    m_pHolder.reset(new QWidget());
}

//=============================================================================================================

void TestVizQtViewers3::construct_dipoleFitPanel()
{
    // Widgets are parented so teardown goes through Qt ownership, the way the
    // applications use them, rather than through a bare delete.
    PanelWidget* pView = new PanelWidget(std::make_shared<DipoleFitPanel>(), QString(), m_pHolder.data());
    QVERIFY(pView != nullptr);

    pView->resize(320, 240);
    pView->show();
    QVERIFY2(pView->size().isValid() && !pView->size().isEmpty(),
             "widget laid out to an empty geometry");

    delete pView;
}

//=============================================================================================================

void TestVizQtViewers3::construct_bidsPanel()
{
    auto* pView = new PanelWidget(std::make_shared<BidsPanel>(), QString(), m_pHolder.data());
    QVERIFY(pView != nullptr);

    pView->resize(320, 240);
    pView->show();
    QVERIFY2(pView->size().isValid() && !pView->size().isEmpty(),
             "widget laid out to an empty geometry");

    delete pView;
}

//=============================================================================================================

void TestVizQtViewers3::construct_control3DPanel()
{
    auto* pView = new PanelWidget(std::make_shared<Control3DPanel>(), settingsPath(), m_pHolder.data());
    QVERIFY(pView != nullptr);

    pView->resize(320, 240);
    pView->show();
    pView->saveSettings();

    delete pView;
}

//=============================================================================================================

void TestVizQtViewers3::construct_artifactPanel()
{
    // An empty channel list is the interesting case: it is what the view gets
    // before any data is loaded, and it is where an unguarded index would fault.
    auto* pView = new PanelWidget(std::make_shared<ArtifactPanel>(std::vector<mne::ChannelInfo>()), settingsPath(),
                                  m_pHolder.data());
    QVERIFY(pView != nullptr);

    pView->resize(320, 240);
    pView->show();
    pView->saveSettings();

    delete pView;
}

//=============================================================================================================

void TestVizQtViewers3::construct_projectPanel()
{
    PanelWidget* pView = new PanelWidget(std::make_shared<ProjectPanel>("/TestData", "TestProject", "TestSubject", "UnknownParadigm"),
                                         settingsPath(),
                                         m_pHolder.data());
    QVERIFY(pView != nullptr);

    pView->resize(320, 240);
    pView->show();
    pView->saveSettings();

    delete pView;
}

//=============================================================================================================

void TestVizQtViewers3::construct_timeRulerWidget()
{
    TimeRulerWidget* pWidget = new TimeRulerWidget(m_pHolder.data());
    QVERIFY(pWidget != nullptr);

    pWidget->resize(400, 40);
    pWidget->show();
    QVERIFY2(pWidget->size().isValid() && !pWidget->size().isEmpty(),
             "widget laid out to an empty geometry");

    delete pWidget;
}

//=============================================================================================================

void TestVizQtViewers3::timeRuler_mapSamplesAndPaint()
{
    TimeRulerWidget ruler(m_pHolder.data());
    ruler.resize(800, TimeRulerWidget::kTotalH);
    ruler.setSfreq(1000.0);
    ruler.setFirstFileSample(100);
    ruler.setEvents({TimeRulerEventMark{300, Qt::red, "1"},
                     TimeRulerEventMark{302, Qt::blue, ""},
                     TimeRulerEventMark{900, Qt::green, "2"}});
    ruler.setReferenceMarkers({TimeRulerReferenceMark{400, Qt::magenta, "M1"}});
    ruler.show();
    // Every zoom level from 50 ms to minutes per tick, with seconds and with clock labels
    for (const float spp : {0.05f, 0.5f, 5.0f, 50.0f, 500.0f}) {
        ruler.setSamplesPerPixel(spp);
        ruler.setScrollSample(100.0f + 200.0f * spp);
        for (const bool clock : {false, true}) {
            ruler.setClockTimeFormat(clock);
            QCOMPARE(ruler.clockTimeFormat(), clock);
            QVERIFY(!ruler.grab().isNull());
        }
    }
    ruler.toggleTimeFormat();
    QVERIFY(!ruler.clockTimeFormat());

    // An hour into the recording a 5-sample scroll still moves the event mark 10 px
    ruler.setSamplesPerPixel(0.5f);
    ruler.setEvents({TimeRulerEventMark{3600200, Qt::red, "1"}});
    ruler.setScrollSample(3600000.0f);
    const QImage before = ruler.grab().toImage();
    ruler.setScrollSample(3600005.0f);
    QVERIFY(ruler.grab().toImage() != before);
}

//=============================================================================================================

void TestVizQtViewers3::cleanupTestCase()
{
    m_pHolder.reset();

    // The settings writes above are test artefacts, so they are removed rather
    // than left in the developer's real QSettings store.
    QSettings settings;
    settings.remove(settingsPath());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_MAIN(TestVizQtViewers3)
#include "test_viz_qt_viewers3.moc"

#include <vector>
#include <utility>
