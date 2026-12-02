//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     eegosportssetupprojectwidget.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Viktor Klueber <Viktor.Klueber@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July 2014
 * @brief    Contains the implementation of the EEGoSportsSetupProjectWidget class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "eegosportssetupprojectwidget.h"
#include "ui_eegosportssetupprojectwidget.h"
#include "../eegosports.h"

#include <mne/channels/asa_electrode_reader.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QFileDialog>
#include <QDate>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace EEGOSPORTSPLUGIN;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

EEGoSportsSetupProjectWidget::EEGoSportsSetupProjectWidget(EEGoSports* pEEGoSports, QWidget* parent)
: QWidget(parent)
, m_pEEGoSports(pEEGoSports)
, m_pUi(std::make_unique<Ui::EEGoSportsSetupProjectWidget>())
{
    m_pUi->setupUi(this);

    // Connect EEG hat
    connect(m_pUi->m_qPushButton_EEGCap, &QPushButton::released,
            this, &EEGoSportsSetupProjectWidget::changeCap);
    connect(m_pUi->m_qLineEdit_EEGCap, &QLineEdit::textChanged,
            this, &EEGoSportsSetupProjectWidget::updateCardinalComboBoxes);

    // Connect cardinal combo boxes and shift spin boxes
    connect(m_pUi->m_comboBox_cardinalMode, &QComboBox::currentTextChanged,
            this, &EEGoSportsSetupProjectWidget::changeCardinalMode);

    connect(m_pUi->m_comboBox_LPA, &QComboBox::currentTextChanged,
            this, &EEGoSportsSetupProjectWidget::onCardinalComboBoxChanged);
    connect(m_pUi->m_comboBox_RPA, &QComboBox::currentTextChanged,
            this, &EEGoSportsSetupProjectWidget::onCardinalComboBoxChanged);
    connect(m_pUi->m_comboBox_Nasion, &QComboBox::currentTextChanged,
            this, &EEGoSportsSetupProjectWidget::onCardinalComboBoxChanged);
    connect(m_pUi->m_doubleSpinBox_LPA, &QDoubleSpinBox::editingFinished,
            this, &EEGoSportsSetupProjectWidget::onCardinalComboBoxChanged);
    connect(m_pUi->m_doubleSpinBox_RPA, &QDoubleSpinBox::editingFinished,
            this, &EEGoSportsSetupProjectWidget::onCardinalComboBoxChanged);
    connect(m_pUi->m_doubleSpinBox_Nasion, &QDoubleSpinBox::editingFinished,
            this, &EEGoSportsSetupProjectWidget::onCardinalComboBoxChanged);

    connect(m_pUi->m_pushButton_cardinalFile, &QPushButton::released,
            this, &EEGoSportsSetupProjectWidget::changeCardinalFile);

    // Connect QLineEdit's
    connect(m_pUi->m_qLineEdit_EEGCap, static_cast<void (QLineEdit::*)(const QString&)>(&QLineEdit::textEdited),
            this, &EEGoSportsSetupProjectWidget::changeQLineEdits);

    initGui();
}

//=============================================================================================================

EEGoSportsSetupProjectWidget::~EEGoSportsSetupProjectWidget()
{
}

//=============================================================================================================

void EEGoSportsSetupProjectWidget::initGui()
{
    // Init location of layout file
    m_pUi->m_qLineEdit_EEGCap->setText(m_pEEGoSports->m_sElcFilePath);

    updateCardinalComboBoxes(m_pEEGoSports->m_sElcFilePath);

    m_pUi->m_doubleSpinBox_LPA->setValue(1e2 * m_pEEGoSports->m_dLPAShift);
    m_pUi->m_doubleSpinBox_RPA->setValue(1e2 * m_pEEGoSports->m_dRPAShift);
    m_pUi->m_doubleSpinBox_Nasion->setValue(1e2 * m_pEEGoSports->m_dNasionShift);

    m_pUi->m_comboBox_LPA->setCurrentText(m_pEEGoSports->m_sLPA);
    m_pUi->m_comboBox_RPA->setCurrentText(m_pEEGoSports->m_sRPA);
    m_pUi->m_comboBox_Nasion->setCurrentText(m_pEEGoSports->m_sNasion);

    m_pUi->m_lineEdit_cardinalFile->setText(m_pEEGoSports->m_sCardinalFilePath);

    //Init cardinal support
    if (m_pEEGoSports->m_bUseTrackedCardinalMode) {
        m_pUi->m_comboBox_cardinalMode->setCurrentText("Use tracked cardinals");
        changeCardinalMode("Use tracked cardinals");
    } else if (m_pEEGoSports->m_bUseElectrodeShiftMode) {
        m_pUi->m_comboBox_cardinalMode->setCurrentText("Use electrode shift");
        changeCardinalMode("Use electrode shift");
    }
}

//=============================================================================================================

void EEGoSportsSetupProjectWidget::changeCardinalMode(const QString& text)
{
    if (text == "Use tracked cardinals") {
        m_pUi->m_label_cardinal->show();
        m_pUi->m_lineEdit_cardinalFile->show();
        m_pUi->m_pushButton_cardinalFile->show();

        m_pUi->m_label_LPA->hide();
        m_pUi->m_doubleSpinBox_LPA->hide();
        m_pUi->m_comboBox_LPA->hide();
        m_pUi->m_label_RPA->hide();
        m_pUi->m_doubleSpinBox_RPA->hide();
        m_pUi->m_comboBox_RPA->hide();
        m_pUi->m_label_Nasion->hide();
        m_pUi->m_doubleSpinBox_Nasion->hide();
        m_pUi->m_comboBox_Nasion->hide();

        m_pEEGoSports->m_bUseTrackedCardinalMode = true;
        m_pEEGoSports->m_bUseElectrodeShiftMode = false;
    } else if (text == "Use electrode shift") {
        m_pUi->m_label_cardinal->hide();
        m_pUi->m_lineEdit_cardinalFile->hide();
        m_pUi->m_pushButton_cardinalFile->hide();

        m_pUi->m_label_LPA->show();
        m_pUi->m_doubleSpinBox_LPA->show();
        m_pUi->m_comboBox_LPA->show();
        m_pUi->m_label_RPA->show();
        m_pUi->m_doubleSpinBox_RPA->show();
        m_pUi->m_comboBox_RPA->show();
        m_pUi->m_label_Nasion->show();
        m_pUi->m_doubleSpinBox_Nasion->show();
        m_pUi->m_comboBox_Nasion->show();

        m_pEEGoSports->m_bUseTrackedCardinalMode = false;
        m_pEEGoSports->m_bUseElectrodeShiftMode = true;
    }

    this->adjustSize();
}

//=============================================================================================================

void EEGoSportsSetupProjectWidget::onCardinalComboBoxChanged()
{
    QString sLPA = m_pUi->m_comboBox_LPA->currentText();
    double dLPAShift = m_pUi->m_doubleSpinBox_LPA->value() * 1e-2;
    QString sRPA = m_pUi->m_comboBox_RPA->currentText();
    double dRPAShift = m_pUi->m_doubleSpinBox_RPA->value() * 1e-2;
    QString sNasion = m_pUi->m_comboBox_Nasion->currentText();
    double dNasionShift = m_pUi->m_doubleSpinBox_Nasion->value() * 1e-2;

    emit cardinalPointsChanged(sLPA, dLPAShift, sRPA, dRPAShift, sNasion, dNasionShift);
}

//=============================================================================================================

void EEGoSportsSetupProjectWidget::updateCardinalComboBoxes(const QString& sPath)
{
    const auto layout = ASAElectrodeReader::read_elc(mne::path_from_utf8(sPath.toStdString()));
    if (!layout) {
        Log::critical("Unable to read elc file.");
        return;
    }
    QStringList elcChannelNames;
    for (const std::string& name : layout->ch_names)
        elcChannelNames << QString::fromStdString(name);

    m_pUi->m_comboBox_LPA->clear();
    m_pUi->m_comboBox_RPA->clear();
    m_pUi->m_comboBox_Nasion->clear();

    m_pUi->m_comboBox_LPA->addItems(elcChannelNames);
    m_pUi->m_comboBox_RPA->addItems(elcChannelNames);
    m_pUi->m_comboBox_Nasion->addItems(elcChannelNames);
}

//=============================================================================================================

void EEGoSportsSetupProjectWidget::changeCap()
{
    QString path = QFileDialog::getOpenFileName(this,
                                                "Change EEG cap layout",
                                                "../resources/mne_scan/plugins/eegosports/loc_files",
                                                tr("Electrode location files (*.elc)"));

    if (path.isEmpty()) {
        path = m_pUi->m_qLineEdit_EEGCap->text();
    }

    m_pUi->m_qLineEdit_EEGCap->setText(path);
    m_pEEGoSports->m_sElcFilePath = m_pUi->m_qLineEdit_EEGCap->text();
}

//=============================================================================================================

void EEGoSportsSetupProjectWidget::changeCardinalFile()
{
    QString path = QFileDialog::getOpenFileName(this,
                                                "Change cardinal file",
                                                "../resources/mne_scan/plugins/loc_files",
                                                tr("Electrode location files (*.elc)"));

    if (path.isEmpty())
        path = m_pUi->m_lineEdit_cardinalFile->text();

    m_pUi->m_lineEdit_cardinalFile->setText(path);
    m_pEEGoSports->m_sCardinalFilePath = m_pUi->m_lineEdit_cardinalFile->text();
}

//=============================================================================================================

void EEGoSportsSetupProjectWidget::changeQLineEdits()
{
    m_pEEGoSports->m_sElcFilePath = m_pUi->m_qLineEdit_EEGCap->text();
}
