//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mne_align.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Implementation of the MNE Align main window.
 */

#include "mne_align.h"

#include "align_3d_view.h"
#include "align_session.h"
#include "align_wizard.h"

#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/viz/backends/qt/qtconversions.h>

#include <QAction>
#include <QCloseEvent>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>

#include <array>
#include <filesystem>
#include <memory>
#include <string>

using namespace mne;
using namespace MNEALIGN;

//=============================================================================================================

MneAlign::MneAlign(QWidget* parent)
: QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("MNE Align"));
    resize(1100, 720);

    buildUi();
    buildMenus();

    // The digitizer is polled on the event loop; its poses reach the wizard and the 3D view
    m_digitizerTimer.setInterval(Digitizer::pollInterval);
    connect(&m_digitizerTimer, &QTimer::timeout, this, [this] {
        m_digitizer.poll();
    });
    Digitizer::Listener listener;
    listener.pointReceived = [this](int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation) {
        m_pWizard->onLivePoint(station, position, orientation);
        m_pView3d->setLiveDigitizerPose(station, position, orientation);
    };
    listener.penButtonPressed = [this](int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation) {
        m_pWizard->onPenButtonPressed(station, position, orientation);
    };
    listener.connectedChanged = [this](bool connected) {
        if (connected) {
            m_digitizerTimer.start();
        } else {
            m_digitizerTimer.stop();
        }
        m_pView3d->setDigitizerConnected(connected);
        onDigitizerConnectedChanged(connected);
    };
    listener.errorOccurred = [this](const std::string& msg) {
        statusBar()->showMessage(QStringLiteral("Digitizer: %1").arg(QString::fromStdString(msg)), 5000);
    };
    m_digitizer.setListener(std::move(listener));
    m_points.set_on_changed([this] {
        onPointsChanged();
    });

    connect(m_pWizard, &AlignWizard::requestSaveTrans,
            this, &MneAlign::onWizardSaveTrans);
    connect(m_pWizard, &AlignWizard::requestSaveDigitisation,
            this, &MneAlign::onWizardSaveDigitisation);
    connect(m_pWizard, &AlignWizard::requestIcpFit,
            this, &MneAlign::onIcpFit);
    connect(m_pWizard, &AlignWizard::digitisationLoaded,
            this, &MneAlign::onWizardDigitisationLoaded);
    connect(m_pWizard, &AlignWizard::bemPathChanged,
            this, &MneAlign::onWizardBemPathChanged);
    connect(m_pWizard, &AlignWizard::stepChanged,
            this, &MneAlign::onWizardStepChanged);

    onDigitizerConnectedChanged(false);
    onWizardStepChanged(m_pWizard->currentStep());

    loadSettings();
}

MneAlign::~MneAlign() = default;

//=============================================================================================================

AlignWizard* MneAlign::wizard() const
{
    return m_pWizard.data();
}

//=============================================================================================================

Align3DView* MneAlign::view3d() const
{
    return m_pView3d.data();
}

//=============================================================================================================

void MneAlign::buildUi()
{
    m_pWizard = new AlignWizard(&m_points, this);
    m_pView3d = new Align3DView(&m_points, this);
    m_pWizard->setMinimumWidth(240);

    m_pSplitter = new QSplitter(Qt::Horizontal, this);
    m_pSplitter->addWidget(m_pWizard);
    m_pSplitter->addWidget(m_pView3d);
    m_pSplitter->setChildrenCollapsible(false);
    m_pSplitter->setStretchFactor(0, 0);
    m_pSplitter->setStretchFactor(1, 4);
    m_pSplitter->setSizes({280, 920});
    setCentralWidget(m_pSplitter);

    m_pStatusBem = new QLabel(QStringLiteral("BEM: (none)"), this);
    m_pStatusDigitizer = new QLabel(QStringLiteral("Digitizer: disconnected"), this);
    statusBar()->addPermanentWidget(m_pStatusBem);
    statusBar()->addPermanentWidget(m_pStatusDigitizer);

    connect(m_pView3d, &Align3DView::surfacePointDoubleClicked,
            m_pWizard, &AlignWizard::onSurfaceDoubleClicked);
}

void MneAlign::onPointsChanged()
{
    m_pWizard->onAcquiredChanged();
    m_pView3d->onPointsChanged();
    // The wizard shows the live pen position with the updated tracker to MRI transform
    m_pWizard->setTrackerTransform(m_pView3d->trackerToMri());
}

void MneAlign::buildMenus()
{
    auto* fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    fileMenu->addAction(QStringLiteral("Open &BEM…"), this, &MneAlign::onOpenBem);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("E&xit"), this, &QWidget::close);

    auto* digMenu = menuBar()->addMenu(QStringLiteral("&Digitizer"));
    digMenu->addAction(QStringLiteral("&Connect…"), this, &MneAlign::onConnectDigitizer);
    digMenu->addAction(QStringLiteral("&Disconnect"), this, &MneAlign::onDisconnectDigitizer);

    auto* helpMenu = menuBar()->addMenu(QStringLiteral("&Help"));
    helpMenu->addAction(QStringLiteral("&About"), this, &MneAlign::onAbout);

    auto* navToolBar = addToolBar(QStringLiteral("Workflow"));
    navToolBar->setMovable(false);
    m_pBackAction = navToolBar->addAction(QStringLiteral("Back"), m_pWizard, &AlignWizard::back);
    m_pNextAction = navToolBar->addAction(QStringLiteral("Next"), m_pWizard, &AlignWizard::next);
    navToolBar->addSeparator();
    m_pStepLabel = new QLabel(this);
    navToolBar->addWidget(m_pStepLabel);
    navToolBar->addSeparator();
    navToolBar->addWidget(new QLabel(QStringLiteral("Views:"), this));
    m_pViewCountCombo = new QComboBox(this);
    m_pViewCountCombo->addItems({QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4")});
    m_pViewCountCombo->setCurrentIndex(0);
    navToolBar->addWidget(m_pViewCountCombo);
    navToolBar->addWidget(new QLabel(QStringLiteral("Camera:"), this));
    m_pCameraPresetCombo = new QComboBox(this);
    m_pCameraPresetCombo->addItems({QStringLiteral("Top"),
                                    QStringLiteral("Perspective"),
                                    QStringLiteral("Front"),
                                    QStringLiteral("Left"),
                                    QStringLiteral("Bottom"),
                                    QStringLiteral("Back"),
                                    QStringLiteral("Right")});
    m_pCameraPresetCombo->setCurrentIndex(1);
    navToolBar->addWidget(m_pCameraPresetCombo);
    navToolBar->addWidget(new QLabel(QStringLiteral("Render:"), this));
    m_pRenderModeCombo = new QComboBox(this);
    m_pRenderModeCombo->addItems({QStringLiteral("Anatomical"), QStringLiteral("Holographic")});
    navToolBar->addWidget(m_pRenderModeCombo);
    navToolBar->addWidget(new QLabel(QStringLiteral("Focus:"), this));
    m_pCameraFocusCombo = new QComboBox(this);
    m_pCameraFocusCombo->addItems({QStringLiteral("Brain"), QStringLiteral("Pointer")});
    navToolBar->addWidget(m_pCameraFocusCombo);
    navToolBar->addWidget(new QLabel(QStringLiteral("Pen:"), this));
    m_pPenStationCombo = new QComboBox(this);
    m_pPenStationCombo->addItems({QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4")});
    navToolBar->addWidget(m_pPenStationCombo);

    connect(m_pViewCountCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                if (m_pView3d) {
                    m_pView3d->setViewCount(index + 1);
                }
            });
    connect(m_pCameraPresetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                if (m_pView3d) {
                    m_pView3d->setCameraPreset(index);
                }
            });
    connect(m_pRenderModeCombo, &QComboBox::currentTextChanged,
            this, [this](const QString& text) {
                if (m_pView3d) {
                    m_pView3d->setRenderMode(text);
                }
            });
    connect(m_pCameraFocusCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                if (m_pView3d) {
                    m_pView3d->setCameraFocus(index == 0 ? CameraFocus::Brain
                                                         : CameraFocus::Pointer);
                }
            });
    connect(m_pPenStationCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                const int station = index + 1;
                if (m_pView3d)
                    m_pView3d->setPenStation(station);
                if (m_pWizard)
                    m_pWizard->setPenStation(station);
            });

    // Push-based UI sync: when BrainView changes its persisted state —
    // either at startup (after loadMultiViewSettings) or on user action —
    // it forwards through Align3DView and we update the combos here.
    // blockSignals prevents the combo's currentIndexChanged from looping
    // back into setViewCount/setRenderMode.
    if (m_pView3d) {
        connect(m_pView3d, &Align3DView::viewCountChanged,
                this, [this](int count) {
                    if (!m_pViewCountCombo)
                        return;
                    QSignalBlocker block(m_pViewCountCombo);
                    m_pViewCountCombo->setCurrentIndex(qBound(1, count, 4) - 1);
                });
        connect(m_pView3d, &Align3DView::renderModeChanged,
                this, [this](const QString& mode) {
                    if (!m_pRenderModeCombo)
                        return;
                    const int idx = m_pRenderModeCombo->findText(mode);
                    if (idx < 0)
                        return;
                    QSignalBlocker block(m_pRenderModeCombo);
                    m_pRenderModeCombo->setCurrentIndex(idx);
                });
    }
}

//=============================================================================================================

void MneAlign::closeEvent(QCloseEvent* event)
{
    saveSettings();
    QMainWindow::closeEvent(event);
}

//=============================================================================================================

void MneAlign::loadSettings()
{
    QSettings s;
    s.beginGroup(QStringLiteral("MneAlign"));

    restoreGeometry(s.value(QStringLiteral("geometry")).toByteArray());
    if (m_pSplitter) {
        const QByteArray ss = s.value(QStringLiteral("splitterState")).toByteArray();
        if (!ss.isEmpty())
            m_pSplitter->restoreState(ss);
    }

    // viewCount and renderMode are owned by BrainView and have already
    // been restored in its constructor; the toolbar combos are kept in
    // sync via the BrainView → Align3DView → MneAlign signal chain set up
    // in buildMenus(). Here we only restore the cameraPreset (which has
    // no BrainView equivalent — BrainView stores the resulting camera
    // quaternion) and the last BEM path.
    const int cameraPreset = qBound(0, s.value(QStringLiteral("cameraPreset"), 1).toInt(), 6);
    const QString bemPath = s.value(QStringLiteral("lastBemPath")).toString();
    s.endGroup();

    if (m_pCameraPresetCombo) {
        QSignalBlocker block(m_pCameraPresetCombo);
        m_pCameraPresetCombo->setCurrentIndex(cameraPreset);
    }

    if (!bemPath.isEmpty() && std::filesystem::exists(bemPath.toStdU16String())) {
        if (m_pWizard)
            m_pWizard->setBemPath(bemPath);
        onWizardBemPathChanged(bemPath);
    }
}

//=============================================================================================================

void MneAlign::saveSettings()
{
    QSettings s;
    s.beginGroup(QStringLiteral("MneAlign"));
    s.setValue(QStringLiteral("geometry"), saveGeometry());
    if (m_pSplitter)
        s.setValue(QStringLiteral("splitterState"), m_pSplitter->saveState());
    if (m_pCameraPresetCombo)
        s.setValue(QStringLiteral("cameraPreset"), m_pCameraPresetCombo->currentIndex());
    s.endGroup();
}

//=============================================================================================================

void MneAlign::onOpenBem()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open BEM surface"),
        QString(), QStringLiteral("FIFF BEM (*.fif *.fif.gz);;All files (*)"));
    if (path.isEmpty())
        return;
    if (m_pWizard) {
        m_pWizard->setBemPath(path);
    }
    onWizardBemPathChanged(path);
}

void MneAlign::onWizardBemPathChanged(const QString& path)
{
    if (path.isEmpty())
        return;

    if (!std::filesystem::exists(path.toStdU16String())) {
        QMessageBox::warning(this, windowTitle(),
                             QStringLiteral("BEM file does not exist:\n%1").arg(path));
        return;
    }

    auto bem = std::make_shared<mne::BEMSurfaceSet>(path.toStdU16String());
    if (m_pView3d)
        m_pView3d->setBem(bem);
    if (m_pStatusBem) {
        m_pStatusBem->setText(QStringLiteral("BEM: %1").arg(QFileInfo(path).fileName()));
    }
    statusBar()->showMessage(QStringLiteral("Loaded BEM: %1").arg(path), 4000);

    QSettings s;
    s.beginGroup(QStringLiteral("MneAlign"));
    s.setValue(QStringLiteral("lastBemPath"), path);
    s.endGroup();
}

//=============================================================================================================

void MneAlign::onConnectDigitizer()
{
    // A Fastrak sits on a USB-serial adapter, which comes first; the simulator needs no hardware.
    QStringList items;
    for (const std::string& port : Digitizer::availablePorts()) {
        items << QString::fromStdString(port);
    }
    items << QStringLiteral("Simulated digitizer (no hardware)");

    bool ok = false;
    const QString choice = QInputDialog::getItem(this, QStringLiteral("Connect digitizer"),
                                                 QStringLiteral("Serial port of the Fastrak:"), items, /*current*/ 0,
                                                 /*editable*/ true, &ok);
    if (!ok)
        return;
    const QString port = choice == items.last() ? QString() : choice;

    if (!m_digitizer.open(port.toStdString())) {
        QMessageBox::warning(this, windowTitle(),
                             QStringLiteral("Failed to open digitizer on '%1'.")
                                 .arg(port.isEmpty() ? QStringLiteral("simulator") : port));
    }
}

void MneAlign::onDisconnectDigitizer()
{
    m_digitizer.close();
}

void MneAlign::onDigitizerConnectedChanged(bool connected)
{
    if (!m_pStatusDigitizer)
        return;
    m_pStatusDigitizer->setText(connected
                                    ? QStringLiteral("Digitizer: %1").arg(QString::fromStdString(m_digitizer.description()))
                                    : QStringLiteral("Digitizer: disconnected"));
}

void MneAlign::onWizardStepChanged(MNEALIGN::AlignStep step)
{
    if (m_pStepLabel) {
        m_pStepLabel->setText(QStringLiteral("Step %1/%2 — %3")
                                  .arg(static_cast<int>(step) + 1)
                                  .arg(AlignWizard::stepCount())
                                  .arg(AlignWizard::titleFor(step)));
    }

    if (m_pBackAction) {
        m_pBackAction->setEnabled(step != AlignStep::Setup);
    }
    if (m_pNextAction) {
        m_pNextAction->setEnabled(step != AlignStep::Done);
    }
}

//=============================================================================================================

void MneAlign::onWizardSaveDigitisation(const QString& outPath)
{
    if (auto written = saveDigitisation(outPath.toStdU16String(), m_points.points()); !written) {
        QMessageBox::warning(this, windowTitle(),
                             QStringLiteral("Save digitisation failed:\n%1").arg(QString::fromStdString(written.error())));
        return;
    }
    statusBar()->showMessage(
        QStringLiteral("Wrote digitisation to %1").arg(outPath), 5000);
}

void MneAlign::onWizardSaveTrans(const QString& outPath)
{
    if (!m_pView3d)
        return;

    if (!saveTrans(outPath.toStdU16String(), mne::viz::qt::toEigen(m_pView3d->headToMri()))) {
        QMessageBox::warning(this, windowTitle(),
                             QStringLiteral("Cannot open %1 for writing.").arg(outPath));
        return;
    }
    statusBar()->showMessage(
        QStringLiteral("Wrote head→MRI transform to %1").arg(outPath), 5000);

    if (m_pWizard)
        m_pWizard->setLastSavedTrans(outPath);
}

void MneAlign::onWizardDigitisationLoaded(const QString& path)
{
    statusBar()->showMessage(
        QStringLiteral("Loaded digitisation from %1").arg(QFileInfo(path).fileName()), 4000);
}

//=============================================================================================================

void MneAlign::onAbout()
{
    QMessageBox::about(this, windowTitle(),
                       QStringLiteral(
                           "<h3>MNE Align</h3>"
                           "<p>Stripped-down <b>mne_inspect</b> variant for Polhemus Fastrak "
                           "digitisation against a head BEM and an EEG cap.</p>"
                           "<p>v" MNE_CPP_VERSION "</p>"));
}

void MneAlign::onIcpFit()
{
    if (!m_pView3d)
        return;
    auto bem = m_pView3d->bem();
    if (!bem || bem->empty()) {
        QMessageBox::warning(this, windowTitle(), QStringLiteral("No BEM surface loaded."));
        return;
    }

    // Refine the progressive alignment; points stay in raw tracker space, the view applies the transform
    constexpr int kIterations = 20;
    const auto result = refineByIcp((*bem)[0], m_points, mne::viz::qt::toEigen(m_pView3d->trackerToMri()),
                                    mne::viz::qt::toEigen(m_pView3d->deviceToHead()), kIterations);
    if (!result) {
        QMessageBox::warning(this, windowTitle(), QString::fromStdString(result.error()));
        return;
    }
    const QMatrix4x4 refinedHeadToMri = mne::viz::qt::toQMatrix(result->headToMri);
    const float rmse = result->rmse;

    // Push override into the 3D view (it bypasses the fiducial-only fit).
    m_pView3d->setHeadToMriOverride(refinedHeadToMri);

    QVector<QPair<QString, float>> residuals;
    for (const auto& [label, residual] : result->residuals) {
        residuals.append({QString::fromStdString(label), residual});
    }

    if (m_pWizard) {
        m_pWizard->setIcpResult(refinedHeadToMri, rmse, residuals,
                                QStringLiteral("ICP, %1 iterations max")
                                    .arg(kIterations));
    }

    statusBar()->showMessage(
        QStringLiteral("ICP fit complete — RMSE: %1 mm").arg(rmse * 1000.0f, 0, 'f', 2), 10000);
}
