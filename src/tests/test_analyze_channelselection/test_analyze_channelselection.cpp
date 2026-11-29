//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_analyze_channelselection.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October, 2026
 * @brief    Drives the mne_analyze channel selection plugin: selecting sensors publishes their channel indices.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <apps/mne_analyze/plugins/channelselection/channelselection.h>
#include <mne/base/string_utils.h>
#include <anShared/Management/analyzedata.h>
#include <anShared/Management/communicator.h>
#include <anShared/Management/event.h>
#include <anShared/Management/eventmanager.h>
#include <anShared/Model/bemdatamodel.h>
#include <anShared/Model/fiffrawviewmodel.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/backends/qt/kit/sceneviewport.h>
#include <mne/viz/panels/channel_selection_panel.h>
#include <mne/viz/backends/qt/viewers/helpers/selectionitem.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QDockWidget>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

using namespace CHANNELSELECTIONPLUGIN;
using namespace mne::analyze;

//=============================================================================================================

class TestAnalyzeChannelSelection : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void publishesTheSelectedChannels();
    void cleanupTestCase();
};

//=============================================================================================================

void TestAnalyzeChannelSelection::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("MNE-CPP-Test"));
    QCoreApplication::setApplicationName(QStringLiteral("test_analyze_channelselection"));
    EventManager::startEventHandling();
}

//=============================================================================================================

void TestAnalyzeChannelSelection::publishesTheSelectedChannels()
{
    const QString dataDir = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/";
    if (!QFile::exists(dataDir + "MEG/sample/sample_audvis_trunc_raw.fif"))
        QSKIP("Sample test data not found");

    auto data = QSharedPointer<AnalyzeData>::create();
    ChannelSelection plugin;
    plugin.setGlobalData(data);
    plugin.init();
    std::unique_ptr<QDockWidget> dock(plugin.getControl());
    std::unique_ptr<QWidget> view(plugin.getView());

    // Removing a model before any recording was shown leaves the plugin alone
    auto bem = data->loadModel<BemDataModel>(dataDir + "subjects/sample/bem/sample-1280-1280-1280-bem.fif");
    plugin.handleEvent(QSharedPointer<Event>::create(MODEL_REMOVED, nullptr, QVariant::fromValue(bem.staticCast<AbstractModel>())));

    auto raw = data->loadModel<FiffRawViewModel>(dataDir + "MEG/sample/sample_audvis_trunc_raw.fif");
    plugin.handleEvent(QSharedPointer<Event>::create(SELECTED_MODEL_CHANGED, nullptr, QVariant::fromValue(raw.staticCast<AbstractModel>())));

    // Showing the recording publishes a selection too; the listener must not count it, so it subscribes only after
    // the event manager has routed everything published so far (it routes in cycles of 40 ms)
    QTRY_VERIFY_WITH_TIMEOUT(!EventManager::hasBufferedEvents(), 20000);
    QTest::qWait(100);

    Communicator listener(QVector<EVENT_TYPE>{CHANNEL_SELECTION_ITEMS});
    std::vector<std::vector<std::string>> names;
    std::vector<std::vector<int>> indices;
    connect(&listener, &Communicator::receivedEvent, this, [&](const QSharedPointer<Event> e) {
        const auto* item = e->getData().value<mne::viz::qt::SelectionItem*>();
        names.push_back(item->m_sChannelName);
        indices.push_back(item->m_iChannelNumber);
    });

    // The panel's controls sit in the dock, its sensor layout in the view
    auto* host = dock->findChild<mne::viz::qt::PanelWidget*>();
    QVERIFY(host);
    QVERIFY(view->isAncestorOf(host->figureViewport()));
    auto* selection = dynamic_cast<mne::viz::ChannelSelectionPanel*>(&host->panel());
    QVERIFY(selection);

    // Each new selection publishes the names and the indices of those channels in the recording
    const std::vector<std::vector<std::string>> selections{{"MEG 0113", "MEG 0112"}, {"MEG 0122", "MEG 0123", "MEG 0121"}};
    for (const std::vector<std::string>& wanted : selections) {
        const std::size_t before = names.size();
        selection->select_channels(wanted);
        // The event manager delivers on its own thread, which a loaded CI machine may delay
        QTRY_VERIFY_WITH_TIMEOUT(names.size() > before, 20000);
        std::vector<std::string> got = names.back();
        std::ranges::sort(got);
        std::vector<std::string> expected = wanted;
        std::ranges::sort(expected);
        QCOMPARE(got, expected);
        std::vector<int> idx = indices.back();
        std::ranges::sort(idx);
        std::vector<int> expectedIdx;
        expectedIdx.reserve(wanted.size());
        for (const std::string& name : wanted) {
            expectedIdx.push_back(static_cast<int>(mne::index_of(raw->getFiffInfo()->ch_names, name)));
        }
        std::ranges::sort(expectedIdx);
        QCOMPARE(idx, expectedIdx);
    }

    // Selecting the same channels again changes nothing, so nothing is published
    const std::size_t published = names.size();
    selection->select_channels(selections.back());
    QTest::qWait(200);
    QCOMPARE(names.size(), published);
}

//=============================================================================================================

void TestAnalyzeChannelSelection::cleanupTestCase()
{
    EventManager::stopEventHandling();
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_MAIN(TestAnalyzeChannelSelection)
#include "test_analyze_channelselection.moc"
