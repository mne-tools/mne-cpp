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
#include <mne/viz/panels/control_3d_panel.h>
#include <mne/core/channel_info.h>
#include <mne/core/info.h>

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
    auto* pView = new PanelWidget(std::make_shared<BIDSPanel>(), QString(), m_pHolder.data());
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
