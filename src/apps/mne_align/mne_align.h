//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mne_align.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Top-level window for the MNE Align app — a stripped-down
 *           variant of `mne_inspect` focused on Polhemus Fastrak
 *           digitisation against a head BEM and an EEG cap.
 */

#ifndef MNE_ALIGN_MNE_ALIGN_H
#define MNE_ALIGN_MNE_ALIGN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitizer.h"
#include <mne/acq/devices/polhemus/digitized_point_set.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QMainWindow>
#include <QPointer>
#include <QTimer>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class QSplitter;
class QLabel;
class QAction;
class QComboBox;

namespace mne
{
class BEMSurfaceSet;
}

//=============================================================================================================
// DEFINE NAMESPACE MNEALIGN
//=============================================================================================================

namespace MNEALIGN
{

enum class AlignStep;

class AlignWizard;
class Align3DView;

//=============================================================================================================
/**
 * @brief Top-level window for the MNE Align digitisation application.
 *
 * Hosts an @ref AlignWizard and an @ref Align3DView side-by-side,
 * coordinates the @ref MNEALIGN::Digitizer, and provides menu/toolbar
 * actions for BEM loading, digitizer connection, and ICP fitting.
 */
class MneAlign : public QMainWindow
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * @brief Constructs the main window.
     *
     * @param[in] parent   Parent widget.
     */
    explicit MneAlign(QWidget* parent = nullptr);

    //=========================================================================================================
    /**
     * @brief Destroys the main window.
     */
    ~MneAlign() override;

    /** @return The seven-step wizard (never null after construction). */
    AlignWizard* wizard() const;

    /** @return The 3-D view widget (never null after construction). */
    Align3DView* view3d() const;

    /** @return The shared digitised-point store. */
    mne::DigitizedPointSet* points()
    {
        return &m_points;
    }

    /** @return The Polhemus digitizer connection (not opened). */
    Digitizer* digitizer()
    {
        return &m_digitizer;
    }

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onOpenBem();
    void onConnectDigitizer();
    void onDisconnectDigitizer();
    void onAbout();
    void onWizardSaveTrans(const QString& outPath);
    void onWizardSaveDigitisation(const QString& outPath);
    void onWizardBemPathChanged(const QString& path);
    void onWizardStepChanged(MNEALIGN::AlignStep step);
    void onWizardDigitisationLoaded(const QString& path);
    void onDigitizerConnectedChanged(bool connected);
    void onIcpFit();

private:
    void buildUi();
    void buildMenus();
    void loadSettings();
    void saveSettings();
    void onPointsChanged();

    mne::DigitizedPointSet m_points; /**< The digitised points; their changes reach the wizard and the view. */
    Digitizer m_digitizer;           /**< The Polhemus digitizer. */
    QTimer m_digitizerTimer;         /**< Polls the digitizer while it is connected. */

    QPointer<QSplitter> m_pSplitter;
    QPointer<AlignWizard> m_pWizard;
    QPointer<Align3DView> m_pView3d;
    QPointer<QAction> m_pBackAction;
    QPointer<QAction> m_pNextAction;
    QPointer<QLabel> m_pStepLabel;
    QPointer<QComboBox> m_pViewCountCombo;
    QPointer<QComboBox> m_pRenderModeCombo;
    QPointer<QComboBox> m_pCameraPresetCombo;
    QPointer<QComboBox> m_pCameraFocusCombo;
    QPointer<QComboBox> m_pPenStationCombo;
    QPointer<QLabel> m_pStatusDigitizer;
    QPointer<QLabel> m_pStatusBem;
};

} // namespace MNEALIGN

#endif // MNE_ALIGN_MNE_ALIGN_H
