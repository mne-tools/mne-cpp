//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     align_wizard.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Implementation of the seven-step MNE Align coregistration wizard.
 */

#include "align_wizard.h"
#include "qt_conversions.h"

#include <array>
#include <format>
#include <string>
#include <string_view>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/dig_point.h>
#include <mne/core/dig_point_set.h>

#include <mne/channels/dig_montage.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_dig_io.h>

#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>

using namespace mne;
using namespace MNEALIGN;

namespace
{

[[maybe_unused]] constexpr int kSetupIdx = 0;
[[maybe_unused]] constexpr int kFiducialsIdx = 1;
[[maybe_unused]] constexpr int kEegIdx = 2;
[[maybe_unused]] constexpr int kHspIdx = 3;
[[maybe_unused]] constexpr int kVerifyIdx = 4;
[[maybe_unused]] constexpr int kSaveIdx = 5;
[[maybe_unused]] constexpr int kDoneIdx = 6;

/** Canonical fiducial capture order. */
constexpr FiducialId kFiducialOrder[] = {FiducialId::NAS, FiducialId::LPA, FiducialId::RPA};

QString fiducialName(FiducialId id)
{
    switch (id) {
        case FiducialId::LPA:
            return QStringLiteral("LPA");
        case FiducialId::NAS:
            return QStringLiteral("NAS");
        case FiducialId::RPA:
            return QStringLiteral("RPA");
    }
    return {};
}

// The kinds of mne::make_standard_montage() the cap combo box offers, in its order
constexpr std::array<std::string_view, 3> kCapKinds{"standard_1020", "standard_1010", "standard_1005"};

// The electrode names of a cap, for the list widget
QStringList electrodeNames(const std::string& kind)
{
    QStringList names;
    if (const auto montage = mne::make_standard_montage(kind)) {
        for (const std::string& name : montage->ch_names)
            names << QString::fromStdString(name);
    }
    return names;
}

QString systemLabel(std::string_view kind)
{
    if (kind == kCapKinds[0])
        return QStringLiteral("10-20");
    if (kind == kCapKinds[1])
        return QStringLiteral("10-10");
    if (kind == kCapKinds[2])
        return QStringLiteral("10-05");
    return QStringLiteral("?");
}

} // namespace

//=============================================================================================================

AlignWizard::AlignWizard(AlignPoints* acquired,
                         Digitizer* digitizer,
                         QWidget* parent)
: QStackedWidget(parent)
, m_pPoints(acquired)
, m_pDigitizer(digitizer)
{
    Q_ASSERT(m_pPoints);

    addWidget(buildSetupPage());
    addWidget(buildFiducialsPage());
    addWidget(buildEegCapPage());
    addWidget(buildHeadShapePage());
    addWidget(buildVerifyPage());
    addWidget(buildSavePage());
    addWidget(buildDonePage());

    if (m_pDigitizer) {
        connect(m_pDigitizer, &Digitizer::pointReceived,
                this, &AlignWizard::onLivePoint);
        connect(m_pDigitizer, &Digitizer::penButtonPressed,
                this, &AlignWizard::onPenButtonPressed);
    }
    connect(m_pPoints, &AlignPoints::pointsChanged,
            this, &AlignWizard::onAcquiredChanged);

    onAcquiredChanged();
    connect(this, &QStackedWidget::currentChanged, this,
            [this](int) { emit stepChanged(currentStep()); });
}

AlignWizard::~AlignWizard() = default;

//=============================================================================================================

int AlignWizard::stepCount()
{
    return 7;
}

QString AlignWizard::titleFor(AlignStep step)
{
    switch (step) {
        case AlignStep::Setup:
            return QStringLiteral("Setup");
        case AlignStep::Fiducials:
            return QStringLiteral("Fiducials");
        case AlignStep::EegCap:
            return QStringLiteral("EEG Cap");
        case AlignStep::HeadShape:
            return QStringLiteral("Head Shape");
        case AlignStep::Verify:
            return QStringLiteral("Verify");
        case AlignStep::Save:
            return QStringLiteral("Save");
        case AlignStep::Done:
            return QStringLiteral("Done");
    }
    return {};
}

AlignStep AlignWizard::currentStep() const
{
    return static_cast<AlignStep>(currentIndex());
}

void AlignWizard::goToStep(AlignStep step)
{
    setCurrentIndex(static_cast<int>(step));
}

void AlignWizard::setBemPath(const QString& path)
{
    m_bemPath = path;
    if (m_pSetupBemLabel) {
        m_pSetupBemLabel->setText(path.isEmpty()
                                      ? QStringLiteral("<i>(no BEM loaded)</i>")
                                      : QFileInfo(path).fileName());
    }
    refreshSaveUi();
    refreshDoneUi();
}

void AlignWizard::next()
{
    if (currentIndex() < count() - 1)
        setCurrentIndex(currentIndex() + 1);
}
void AlignWizard::back()
{
    if (currentIndex() > 0)
        setCurrentIndex(currentIndex() - 1);
}

void AlignWizard::setPenStation(int station)
{
    m_penStation = qBound(1, station, 4);
}

//=============================================================================================================
// Live cursor
//=============================================================================================================

void AlignWizard::onLivePoint(int station, const Eigen::Vector3f& pos, const Eigen::Quaternionf& /*ori*/)
{
    // Only track the pen station for capture
    if (station != m_penStation)
        return;

    m_lastLivePos = toQt(pos);
    const bool wasLive = m_haveLive;
    m_haveLive = true;

    // First live sample: enable capture buttons
    if (!wasLive) {
        refreshFiducialUi();
        refreshEegUi();
        refreshHeadShapeUi();
    }

    const QVector3D mapped = m_trackerToMri.map(m_lastLivePos);
    const auto liveStr = QStringLiteral("live: (%1, %2, %3) m")
                             .arg(mapped.x(), 0, 'f', 4)
                             .arg(mapped.y(), 0, 'f', 4)
                             .arg(mapped.z(), 0, 'f', 4);
    if (m_pFidLiveLabel)
        m_pFidLiveLabel->setText(liveStr);
    if (m_pEegLiveLabel)
        m_pEegLiveLabel->setText(liveStr);
    if (m_pHspLiveLabel)
        m_pHspLiveLabel->setText(liveStr);
}

void AlignWizard::onPenButtonPressed(int station, const Eigen::Vector3f& pos, const Eigen::Quaternionf& /*ori*/)
{
    if (station != m_penStation)
        return;

    // Use the frozen position as the capture point
    m_lastLivePos = toQt(pos);
    m_haveLive = true;

    switch (currentStep()) {
        case AlignStep::Fiducials:
            onCaptureFiducial();
            break;
        case AlignStep::EegCap:
            onCaptureEeg();
            break;
        case AlignStep::HeadShape:
            onCaptureHsp();
            break;
        default:
            break;
    }
}

void AlignWizard::onAcquiredChanged()
{
    refreshSetupTwinUi();
    refreshFiducialUi();
    refreshEegUi();
    refreshHeadShapeUi();
    refreshVerifyUi();
    refreshSaveUi();
    refreshDoneUi();
}

//=============================================================================================================
// Setup page
//=============================================================================================================

QWidget* AlignWizard::buildSetupPage()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);

    lay->addWidget(new QLabel(QStringLiteral("<h2>Step 1 — Setup</h2>"
                                             "Pick the head BEM surface and the EEG cap "
                                             "to be used for the digitisation session."),
                              page));

    auto bemRow = std::make_unique<QHBoxLayout>();
    auto* bemBtn = new QPushButton(QStringLiteral("Load BEM…"), page);
    m_pSetupBemLabel = new QLabel(QStringLiteral("<i>(no BEM loaded)</i>"), page);
    m_pSetupBemLabel->setWordWrap(true);
    bemRow->addWidget(bemBtn);
    bemRow->addWidget(m_pSetupBemLabel, /*stretch*/ 1);
    lay->addLayout(bemRow.release());

    auto capRow = std::make_unique<QHBoxLayout>();
    capRow->addWidget(new QLabel(QStringLiteral("EEG cap:"), page));
    m_pSetupCapCombo = new QComboBox(page);
    m_pSetupCapCombo->addItem(QStringLiteral("10-20 (21 electrodes)"),
                              QVariant::fromValue(0));
    m_pSetupCapCombo->addItem(QStringLiteral("10-10 (81 electrodes)"),
                              QVariant::fromValue(1));
    m_pSetupCapCombo->addItem(QStringLiteral("10-05 (345 electrodes)"),
                              QVariant::fromValue(2));
    capRow->addWidget(m_pSetupCapCombo, 1);
    lay->addLayout(capRow.release());

    lay->addWidget(new QLabel(QStringLiteral(
                                  "<b>Twin fiducials:</b> Select a fiducial below, then "
                                  "<b>double-click</b> on the BEM surface to place it."),
                              page));

    // Fiducial selection buttons
    auto fidRow = std::make_unique<QHBoxLayout>();
    m_pTwinNasBtn = new QPushButton(QStringLiteral("NAS"), page);
    m_pTwinLpaBtn = new QPushButton(QStringLiteral("LPA"), page);
    m_pTwinRpaBtn = new QPushButton(QStringLiteral("RPA"), page);
    m_pTwinNasBtn->setCheckable(true);
    m_pTwinLpaBtn->setCheckable(true);
    m_pTwinRpaBtn->setCheckable(true);
    m_pTwinNasBtn->setChecked(true); // NAS selected by default
    fidRow->addWidget(m_pTwinNasBtn);
    fidRow->addWidget(m_pTwinLpaBtn);
    fidRow->addWidget(m_pTwinRpaBtn);
    lay->addLayout(fidRow.release());

    auto selectFid = [this](FiducialId id) {
        m_selectedTwinFid = id;
        m_pTwinNasBtn->setChecked(id == FiducialId::NAS);
        m_pTwinLpaBtn->setChecked(id == FiducialId::LPA);
        m_pTwinRpaBtn->setChecked(id == FiducialId::RPA);
    };
    connect(m_pTwinNasBtn, &QPushButton::clicked, this, [selectFid] { selectFid(FiducialId::NAS); });
    connect(m_pTwinLpaBtn, &QPushButton::clicked, this, [selectFid] { selectFid(FiducialId::LPA); });
    connect(m_pTwinRpaBtn, &QPushButton::clicked, this, [selectFid] { selectFid(FiducialId::RPA); });

    m_pSetupTwinFidLabel = new QLabel(page);
    m_pSetupTwinFidLabel->setTextFormat(Qt::RichText);
    lay->addWidget(m_pSetupTwinFidLabel);

    lay->addStretch(1);

    connect(bemBtn, &QPushButton::clicked, this, &AlignWizard::onPickBemFile);
    connect(m_pSetupCapCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &AlignWizard::onCapComboChanged);
    return page;
}

void AlignWizard::onPickBemFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open BEM surface"),
        QString(), QStringLiteral("FIFF BEM (*.fif *.fif.gz);;All files (*)"));
    if (path.isEmpty())
        return;

    setBemPath(path);
    emit bemPathChanged(path);
}

void AlignWizard::onCapComboChanged(int index)
{
    if (!m_pSetupCapCombo)
        return;
    const QVariant v = m_pSetupCapCombo->itemData(index);
    if (!v.isValid())
        return;
    m_capKind = std::string(kCapKinds.at(static_cast<std::size_t>(v.toInt())));
    emit capChanged(m_capKind);
    refreshEegUi();
}

void AlignWizard::onSurfaceDoubleClicked(const QVector3D& worldPos)
{
    // Only handle double-clicks in the Setup step
    if (currentStep() != AlignStep::Setup)
        return;

    // Place the currently selected twin fiducial
    m_pPoints->set_twin_fiducial(m_selectedTwinFid, toEigen(worldPos));
    refreshSetupTwinUi();

    // Auto-advance to next unset fiducial
    for (FiducialId id : kFiducialOrder) {
        if (!m_pPoints->has_twin_fiducial(id)) {
            m_selectedTwinFid = id;
            if (m_pTwinNasBtn)
                m_pTwinNasBtn->setChecked(id == FiducialId::NAS);
            if (m_pTwinLpaBtn)
                m_pTwinLpaBtn->setChecked(id == FiducialId::LPA);
            if (m_pTwinRpaBtn)
                m_pTwinRpaBtn->setChecked(id == FiducialId::RPA);
            break;
        }
    }
}

void AlignWizard::refreshSetupTwinUi()
{
    if (!m_pSetupTwinFidLabel)
        return;

    QString html;
    for (FiducialId id : kFiducialOrder) {
        const bool have = m_pPoints->has_twin_fiducial(id);
        const bool selected = (id == m_selectedTwinFid);
        const QString mark = have ? QStringLiteral("✔") : QStringLiteral("○");
        QString posStr;
        if (have) {
            const QVector3D p = toQt(m_pPoints->twin_fiducial(id));
            posStr = QStringLiteral(" (%1, %2, %3)")
                         .arg(p.x(), 0, 'f', 4)
                         .arg(p.y(), 0, 'f', 4)
                         .arg(p.z(), 0, 'f', 4);
        }
        const QString style = selected ? QStringLiteral(" style='color:#FFD700;'") : QString();
        html += QStringLiteral("<span%4>%1 <b>%2</b>%3</span><br>")
                    .arg(mark, fiducialName(id), posStr, style);
    }

    html += QStringLiteral("Double-click on surface to place <b>%1</b>")
                .arg(fiducialName(m_selectedTwinFid));
    m_pSetupTwinFidLabel->setText(html);
}

//=============================================================================================================
// Fiducials page
//=============================================================================================================

QWidget* AlignWizard::buildFiducialsPage()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);

    lay->addWidget(new QLabel(QStringLiteral("<h2>Step 2 — Fiducials</h2>"
                                             "Capture <b>NAS</b>, <b>LPA</b>, <b>RPA</b> in turn. "
                                             "Hold the stylus on the landmark and press the "
                                             "<b>pen button</b> to capture, or use the button below."),
                              page));

    m_pFidStatusLabel = new QLabel(page);
    m_pFidStatusLabel->setTextFormat(Qt::RichText);
    lay->addWidget(m_pFidStatusLabel);

    // Fiducial selection buttons — click to (re)select target
    auto fidRow = std::make_unique<QHBoxLayout>();
    m_pFidNasBtn = new QPushButton(QStringLiteral("NAS"), page);
    m_pFidLpaBtn = new QPushButton(QStringLiteral("LPA"), page);
    m_pFidRpaBtn = new QPushButton(QStringLiteral("RPA"), page);
    m_pFidNasBtn->setCheckable(true);
    m_pFidLpaBtn->setCheckable(true);
    m_pFidRpaBtn->setCheckable(true);
    m_pFidNasBtn->setChecked(true);
    fidRow->addWidget(m_pFidNasBtn);
    fidRow->addWidget(m_pFidLpaBtn);
    fidRow->addWidget(m_pFidRpaBtn);
    lay->addLayout(fidRow.release());

    auto selectFidTarget = [this](FiducialId id) {
        m_selectedFiducial = id;
        m_pFidNasBtn->setChecked(id == FiducialId::NAS);
        m_pFidLpaBtn->setChecked(id == FiducialId::LPA);
        m_pFidRpaBtn->setChecked(id == FiducialId::RPA);
        refreshFiducialUi();
    };
    connect(m_pFidNasBtn, &QPushButton::clicked, this, [selectFidTarget] { selectFidTarget(FiducialId::NAS); });
    connect(m_pFidLpaBtn, &QPushButton::clicked, this, [selectFidTarget] { selectFidTarget(FiducialId::LPA); });
    connect(m_pFidRpaBtn, &QPushButton::clicked, this, [selectFidTarget] { selectFidTarget(FiducialId::RPA); });

    m_pFidLiveLabel = new QLabel(QStringLiteral("live: —"), page);
    lay->addWidget(m_pFidLiveLabel);

    auto btnRow = std::make_unique<QHBoxLayout>();
    m_pFidCaptureBtn = new QPushButton(QStringLiteral("Capture"), page);
    m_pFidUndoBtn = new QPushButton(QStringLiteral("Undo last"), page);
    auto* fidLoadBtn = new QPushButton(QStringLiteral("Load FIFF…"), page);
    fidLoadBtn->setToolTip(QStringLiteral(
        "Import an existing digitisation (ISOTRAK) from a FIFF .fif file "
        "instead of capturing live with the Polhemus FASTRAK."));
    btnRow->addWidget(m_pFidCaptureBtn);
    btnRow->addWidget(m_pFidUndoBtn);
    btnRow->addWidget(fidLoadBtn);
    btnRow->addStretch(1);
    lay->addLayout(btnRow.release());

    lay->addStretch(1);

    connect(m_pFidCaptureBtn, &QPushButton::clicked, this, &AlignWizard::onCaptureFiducial);
    connect(m_pFidUndoBtn, &QPushButton::clicked, this, &AlignWizard::onUndoFiducial);
    connect(fidLoadBtn, &QPushButton::clicked, this, &AlignWizard::onLoadDigiFiff);
    return page;
}

FiducialId AlignWizard::nextFiducial(bool* allDone) const
{
    for (FiducialId id : kFiducialOrder) {
        if (!m_pPoints->has_fiducial(id)) {
            if (allDone)
                *allDone = false;
            return id;
        }
    }
    if (allDone)
        *allDone = true;
    return FiducialId::NAS;
}

void AlignWizard::refreshFiducialUi()
{
    if (!m_pFidStatusLabel)
        return;

    QString html;
    for (FiducialId id : kFiducialOrder) {
        const bool have = m_pPoints->has_fiducial(id);
        const bool selected = (id == m_selectedFiducial);
        const QString mark = have ? QStringLiteral("✔") : QStringLiteral("○");
        const QString style = selected ? QStringLiteral(" style='color:#FFD700;'") : QString();
        html += QStringLiteral("<span%3>%1 <b>%2</b></span><br>")
                    .arg(mark, fiducialName(id), style);
    }
    html += QStringLiteral("Target: <b>%1</b> — press pen button or Capture")
                .arg(fiducialName(m_selectedFiducial));
    m_pFidStatusLabel->setText(html);

    if (m_pFidCaptureBtn) {
        m_pFidCaptureBtn->setEnabled(m_haveLive);
        m_pFidCaptureBtn->setText(
            QStringLiteral("Capture %1").arg(fiducialName(m_selectedFiducial)));
    }
    if (m_pFidUndoBtn) {
        m_pFidUndoBtn->setEnabled(m_pPoints->count_of(DigitizedPointKind::Fiducial) > 0);
    }
}

void AlignWizard::onCaptureFiducial()
{
    if (!m_haveLive)
        return;

    const FiducialId target = m_selectedFiducial;

    // Remove existing capture of this fiducial if re-recording
    if (m_pPoints->has_fiducial(target)) {
        m_pPoints->remove_fiducial(target);
    }

    DigitizedPoint p;
    p.kind = DigitizedPointKind::Fiducial;
    p.label = fiducialName(target).toStdString();
    p.ident_number = static_cast<int>(target);
    p.position = toEigen(m_lastLivePos);
    m_pPoints->append(p);

    // Auto-advance to next uncaptured fiducial
    for (FiducialId id : kFiducialOrder) {
        if (!m_pPoints->has_fiducial(id)) {
            m_selectedFiducial = id;
            if (m_pFidNasBtn)
                m_pFidNasBtn->setChecked(id == FiducialId::NAS);
            if (m_pFidLpaBtn)
                m_pFidLpaBtn->setChecked(id == FiducialId::LPA);
            if (m_pFidRpaBtn)
                m_pFidRpaBtn->setChecked(id == FiducialId::RPA);
            break;
        }
    }
    refreshFiducialUi();
}

void AlignWizard::onUndoFiducial()
{
    m_pPoints->undo_last(DigitizedPointKind::Fiducial);
}

//=============================================================================================================
// EEG cap page
//=============================================================================================================

QWidget* AlignWizard::buildEegCapPage()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);

    lay->addWidget(new QLabel(QStringLiteral("<h2>Step 3 — EEG electrodes</h2>"
                                             "Walk the cap and capture every electrode. "
                                             "Press the <b>pen button</b> or the button below. "
                                             "Captured electrodes are marked with ✔."),
                              page));

    m_pEegList = new QListWidget(page);
    m_pEegList->setSelectionMode(QAbstractItemView::NoSelection);
    lay->addWidget(m_pEegList, 1);

    m_pEegLiveLabel = new QLabel(QStringLiteral("live: —"), page);
    lay->addWidget(m_pEegLiveLabel);

    auto btnRow = std::make_unique<QHBoxLayout>();
    m_pEegCaptureBtn = new QPushButton(QStringLiteral("Capture"), page);
    m_pEegUndoBtn = new QPushButton(QStringLiteral("Undo last"), page);
    btnRow->addWidget(m_pEegCaptureBtn);
    btnRow->addWidget(m_pEegUndoBtn);
    btnRow->addStretch(1);
    lay->addLayout(btnRow.release());

    connect(m_pEegCaptureBtn, &QPushButton::clicked, this, &AlignWizard::onCaptureEeg);
    connect(m_pEegUndoBtn, &QPushButton::clicked, this, &AlignWizard::onUndoEeg);
    return page;
}

QString AlignWizard::nextEegLabel(int* outIdent) const
{
    const QStringList names = electrodeNames(m_capKind);
    const int captured = m_pPoints->count_of(DigitizedPointKind::Eeg);
    if (captured >= names.size()) {
        if (outIdent)
            *outIdent = 0;
        return {};
    }
    if (outIdent)
        *outIdent = captured + 1;
    return names.at(captured);
}

void AlignWizard::refreshEegUi()
{
    if (!m_pEegList)
        return;

    const QStringList names = electrodeNames(m_capKind);
    const int captured = m_pPoints->count_of(DigitizedPointKind::Eeg);

    if (m_pEegList->count() != names.size()) {
        m_pEegList->clear();
        for (const QString& n : names) {
            m_pEegList->addItem(n);
        }
    }
    for (int i = 0; i < m_pEegList->count(); ++i) {
        QListWidgetItem* it = m_pEegList->item(i);
        const bool done = (i < captured);
        const bool nextItem = (i == captured);
        it->setText(QStringLiteral("%1 %2%3")
                        .arg(done ? QStringLiteral("✔") : QStringLiteral("○"),
                             names.at(i),
                             nextItem ? QStringLiteral("    ← next") : QString()));
    }
    if (captured < m_pEegList->count()) {
        m_pEegList->scrollToItem(m_pEegList->item(captured));
    }

    int nextIdent = 0;
    const QString nextName = nextEegLabel(&nextIdent);
    if (m_pEegCaptureBtn) {
        m_pEegCaptureBtn->setEnabled(!nextName.isEmpty() && m_haveLive);
        m_pEegCaptureBtn->setText(nextName.isEmpty()
                                      ? QStringLiteral("Capture")
                                      : QStringLiteral("Capture %1").arg(nextName));
    }
    if (m_pEegUndoBtn) {
        m_pEegUndoBtn->setEnabled(captured > 0);
    }
}

void AlignWizard::onCaptureEeg()
{
    if (!m_haveLive)
        return;
    int ident = 0;
    const QString name = nextEegLabel(&ident);
    if (name.isEmpty())
        return;

    DigitizedPoint p;
    p.kind = DigitizedPointKind::Eeg;
    p.label = name.toStdString();
    p.ident_number = ident;
    p.position = toEigen(m_lastLivePos);
    m_pPoints->append(p);
}

void AlignWizard::onUndoEeg()
{
    m_pPoints->undo_last(DigitizedPointKind::Eeg);
}

//=============================================================================================================
// Head-shape page
//=============================================================================================================

QWidget* AlignWizard::buildHeadShapePage()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);

    lay->addWidget(new QLabel(QStringLiteral("<h2>Step 4 — Head shape</h2>"
                                             "Sweep the stylus over the scalp and press the "
                                             "<b>pen button</b> or <b>Capture</b> below to add "
                                             "head-shape points (FIFF <code>EXTRA</code>)."),
                              page));

    m_pHspCountLabel = new QLabel(page);
    lay->addWidget(m_pHspCountLabel);

    m_pHspLiveLabel = new QLabel(QStringLiteral("live: —"), page);
    lay->addWidget(m_pHspLiveLabel);

    auto btnRow = std::make_unique<QHBoxLayout>();
    m_pHspCaptureBtn = new QPushButton(QStringLiteral("Capture"), page);
    m_pHspUndoBtn = new QPushButton(QStringLiteral("Undo last"), page);
    btnRow->addWidget(m_pHspCaptureBtn);
    btnRow->addWidget(m_pHspUndoBtn);
    btnRow->addStretch(1);
    lay->addLayout(btnRow.release());

    lay->addStretch(1);

    connect(m_pHspCaptureBtn, &QPushButton::clicked, this, &AlignWizard::onCaptureHsp);
    connect(m_pHspUndoBtn, &QPushButton::clicked, this, &AlignWizard::onUndoHsp);
    return page;
}

void AlignWizard::refreshHeadShapeUi()
{
    if (!m_pHspCountLabel)
        return;
    const int n = m_pPoints->count_of(DigitizedPointKind::HeadShape);
    m_pHspCountLabel->setText(QStringLiteral("Captured head-shape points: <b>%1</b>").arg(n));
    if (m_pHspCaptureBtn)
        m_pHspCaptureBtn->setEnabled(m_haveLive);
    if (m_pHspUndoBtn)
        m_pHspUndoBtn->setEnabled(n > 0);
}

void AlignWizard::onCaptureHsp()
{
    if (!m_haveLive)
        return;
    const int n = m_pPoints->count_of(DigitizedPointKind::HeadShape);
    DigitizedPoint p;
    p.kind = DigitizedPointKind::HeadShape;
    p.label = std::format("HSP-{}", n + 1);
    p.ident_number = n + 1;
    p.position = toEigen(m_lastLivePos);
    m_pPoints->append(p);
}

void AlignWizard::onUndoHsp()
{
    m_pPoints->undo_last(DigitizedPointKind::HeadShape);
}

//=============================================================================================================
// Verify page
//=============================================================================================================

QWidget* AlignWizard::buildVerifyPage()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);

    lay->addWidget(new QLabel(QStringLiteral(
                                  "<h2>Step 5 — Verify</h2>"
                                  "Run ICP to refine the fiducial-based coregistration, then "
                                  "inspect the per-fiducial residuals and overall RMSE before "
                                  "saving the transform."),
                              page));

    m_pVerifyIcpBtn = new QPushButton(QStringLiteral("Run ICP Fit"), page);
    lay->addWidget(m_pVerifyIcpBtn);

    m_pVerifyLabel = new QLabel(page);
    m_pVerifyLabel->setTextFormat(Qt::RichText);
    m_pVerifyLabel->setWordWrap(true);
    lay->addWidget(m_pVerifyLabel);

    lay->addStretch(1);

    connect(m_pVerifyIcpBtn, &QPushButton::clicked, this,
            [this]() { emit requestIcpFit(); });
    return page;
}

void AlignWizard::refreshVerifyUi()
{
    if (!m_pVerifyLabel)
        return;

    if (!m_haveIcpResult) {
        m_pVerifyLabel->setText(QStringLiteral(
            "<i>No ICP fit yet. Capture or load all three fiducials, then "
            "click <b>Run ICP Fit</b> above.</i>"));
        return;
    }

    QString html = QStringLiteral(
                       "<b>Source:</b> %1<br>"
                       "<b>RMSE:</b> %2 mm<br><br>"
                       "<b>Per-point residuals:</b><br>")
                       .arg(m_lastIcpSource)
                       .arg(m_lastIcpRmse * 1000.0f, 0, 'f', 2);

    if (m_lastIcpResiduals.isEmpty()) {
        html += QStringLiteral("<i>(none reported)</i>");
    } else {
        for (const auto& r : m_lastIcpResiduals) {
            html += QStringLiteral("&nbsp;&nbsp;%1: %2 mm<br>")
                        .arg(r.first)
                        .arg(r.second * 1000.0f, 0, 'f', 2);
        }
    }
    m_pVerifyLabel->setText(html);
}

//=============================================================================================================
// Save page
//=============================================================================================================

QWidget* AlignWizard::buildSavePage()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);

    lay->addWidget(new QLabel(QStringLiteral(
                                  "<h2>Step 6 — Save</h2>"
                                  "Write the head→MRI coregistration to a <code>-trans.fif</code> "
                                  "file. Optionally, also export the captured digitisation as a "
                                  "FIFF <code>FIFFB_ISOTRAK</code> point set."),
                              page));

    m_pSaveSummaryLabel = new QLabel(page);
    m_pSaveSummaryLabel->setTextFormat(Qt::RichText);
    lay->addWidget(m_pSaveSummaryLabel);

    m_pIcpStatusLabel = new QLabel(page);
    m_pIcpStatusLabel->setTextFormat(Qt::RichText);
    lay->addWidget(m_pIcpStatusLabel);

    m_pSaveTransBtn = new QPushButton(QStringLiteral("Save -trans.fif…"), page);
    lay->addWidget(m_pSaveTransBtn);

    m_pSaveDigiBtn = new QPushButton(QStringLiteral("Save digitisation FIFF…"), page);
    lay->addWidget(m_pSaveDigiBtn);

    lay->addStretch(1);

    connect(m_pSaveTransBtn, &QPushButton::clicked, this, &AlignWizard::onSaveTransClicked);
    connect(m_pSaveDigiBtn, &QPushButton::clicked, this, &AlignWizard::onSaveDigitisationClicked);
    return page;
}

void AlignWizard::refreshSaveUi()
{
    if (m_pSaveSummaryLabel) {
        const int nFid = m_pPoints->count_of(DigitizedPointKind::Fiducial);
        const int nEeg = m_pPoints->count_of(DigitizedPointKind::Eeg);
        const int nHsp = m_pPoints->count_of(DigitizedPointKind::HeadShape);
        m_pSaveSummaryLabel->setText(
            QStringLiteral("BEM: <b>%1</b><br>"
                           "Cap: <b>%2</b><br>"
                           "Fiducials: <b>%3 / 3</b><br>"
                           "EEG electrodes: <b>%4</b><br>"
                           "Head-shape points: <b>%5</b>")
                .arg(m_bemPath.isEmpty() ? QStringLiteral("(none)") : QFileInfo(m_bemPath).fileName(),
                     systemLabel(m_capKind))
                .arg(nFid)
                .arg(nEeg)
                .arg(nHsp));
    }
    if (m_pIcpStatusLabel) {
        if (m_haveIcpResult) {
            m_pIcpStatusLabel->setText(
                QStringLiteral("Coregistration: <b>%1</b> — RMSE %2 mm")
                    .arg(m_lastIcpSource)
                    .arg(m_lastIcpRmse * 1000.0f, 0, 'f', 2));
        } else {
            m_pIcpStatusLabel->setText(QStringLiteral(
                "<i>Coregistration: fiducial fit only (no ICP refinement yet).</i>"));
        }
    }
    if (m_pSaveTransBtn) {
        m_pSaveTransBtn->setEnabled(m_pPoints->has_all_twin_fiducials() && m_pPoints->has_fiducial(FiducialId::NAS) && m_pPoints->has_fiducial(FiducialId::LPA) && m_pPoints->has_fiducial(FiducialId::RPA));
    }
    if (m_pSaveDigiBtn) {
        m_pSaveDigiBtn->setEnabled(m_pPoints->count_of(DigitizedPointKind::Fiducial) > 0 || m_pPoints->count_of(DigitizedPointKind::Eeg) > 0 || m_pPoints->count_of(DigitizedPointKind::HeadShape) > 0);
    }
}

//=============================================================================================================
// Done page
//=============================================================================================================

QWidget* AlignWizard::buildDonePage()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);

    lay->addWidget(new QLabel(QStringLiteral(
                                  "<h2>Step 7 — Done</h2>"
                                  "The coregistration session is complete. The summary below "
                                  "lists the artefacts produced. You can return to any earlier "
                                  "step with the Back button to refine the fit."),
                              page));

    m_pDoneLabel = new QLabel(page);
    m_pDoneLabel->setTextFormat(Qt::RichText);
    m_pDoneLabel->setWordWrap(true);
    lay->addWidget(m_pDoneLabel);

    lay->addStretch(1);
    return page;
}

void AlignWizard::refreshDoneUi()
{
    if (!m_pDoneLabel)
        return;
    const int nFid = m_pPoints->count_of(DigitizedPointKind::Fiducial);
    const int nEeg = m_pPoints->count_of(DigitizedPointKind::Eeg);
    const int nHsp = m_pPoints->count_of(DigitizedPointKind::HeadShape);

    QString html = QStringLiteral(
                       "<b>BEM:</b> %1<br>"
                       "<b>Cap:</b> %2<br>"
                       "<b>Captured:</b> %3 fiducials, %4 EEG, %5 HSP<br>")
                       .arg(m_bemPath.isEmpty() ? QStringLiteral("(none)") : QFileInfo(m_bemPath).fileName(),
                            systemLabel(m_capKind))
                       .arg(nFid)
                       .arg(nEeg)
                       .arg(nHsp);

    if (m_haveIcpResult) {
        html += QStringLiteral("<b>ICP RMSE:</b> %1 mm (%2)<br>")
                    .arg(m_lastIcpRmse * 1000.0f, 0, 'f', 2)
                    .arg(m_lastIcpSource);
    } else {
        html += QStringLiteral("<b>ICP:</b> <i>not performed</i><br>");
    }

    if (!m_lastSavedTransPath.isEmpty()) {
        html += QStringLiteral("<b>Saved -trans.fif:</b> %1")
                    .arg(QFileInfo(m_lastSavedTransPath).fileName());
    } else {
        html += QStringLiteral("<i>-trans.fif not yet saved.</i>");
    }
    m_pDoneLabel->setText(html);
}

//=============================================================================================================
// Save handlers
//=============================================================================================================

void AlignWizard::onSaveTransClicked()
{
    const QString suggested = m_bemPath.isEmpty()
        ? QStringLiteral("subject-trans.fif")
        : QFileInfo(m_bemPath).completeBaseName() + QStringLiteral("-trans.fif");
    const QString out = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save head→MRI transform"),
        suggested, QStringLiteral("FIFF transforms (*.fif)"));
    if (out.isEmpty())
        return;
    emit requestSaveTrans(out);
}

void AlignWizard::onSaveDigitisationClicked()
{
    const QString out = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save digitisation"),
        QStringLiteral("digitisation.fif"),
        QStringLiteral("FIFF (*.fif)"));
    if (out.isEmpty())
        return;
    emit requestSaveDigitisation(out);
}

//=============================================================================================================
// FIFF digitisation load
//=============================================================================================================

void AlignWizard::onLoadDigiFiff()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Load digitisation FIFF"),
        QString(), QStringLiteral("FIFF (*.fif *.fif.gz)"));
    if (path.isEmpty())
        return;

    mne::DigPointSet set;
    try {
        set = read_dig_fif(path.toStdU16String()).value();
    } catch (const std::exception& e) {
        QMessageBox::warning(this, QStringLiteral("Load digitisation"),
                             QStringLiteral("Failed to read %1:\n%2").arg(path, QString::fromUtf8(e.what())));
        return;
    }
    if (set.empty()) {
        QMessageBox::warning(this, QStringLiteral("Load digitisation"),
                             QStringLiteral("No digitisation points found in:\n%1").arg(path));
        return;
    }

    // Replace current capture with the imported set.
    m_pPoints->clear();
    int hspIdent = 1;
    int eegIdent = 1;
    for (qint32 i = 0; i < std::ssize(set); ++i) {
        const mne::DigPoint& dp = set[i];
        DigitizedPoint p;
        p.position = Eigen::Vector3f(dp.r[0], dp.r[1], dp.r[2]);
        switch (dp.kind) {
            case FIFFV_POINT_CARDINAL: {
                p.kind = DigitizedPointKind::Fiducial;
                // FIFF cardinal idents: 1=LPA, 2=Nasion, 3=RPA (mne-python convention).
                FiducialId id = FiducialId::NAS;
                switch (dp.ident) {
                    case 1:
                        id = FiducialId::LPA;
                        break;
                    case 2:
                        id = FiducialId::NAS;
                        break;
                    case 3:
                        id = FiducialId::RPA;
                        break;
                    default:
                        continue;
                }
                p.ident_number = static_cast<int>(id);
                p.label = (id == FiducialId::LPA) ? "LPA"
                    : (id == FiducialId::NAS)     ? "NAS"
                                                  : "RPA";
                break;
            }
            case FIFFV_POINT_EEG:
                p.kind = DigitizedPointKind::Eeg;
                p.ident_number = eegIdent++;
                p.label = std::format("EEG-{}", p.ident_number);
                break;
            case FIFFV_POINT_EXTRA:
                p.kind = DigitizedPointKind::HeadShape;
                p.ident_number = hspIdent++;
                p.label = std::format("HSP-{}", p.ident_number);
                break;
            default:
                // Skip HPI / ECG / unknown for now.
                continue;
        }
        m_pPoints->append(p);
    }

    emit digitisationLoaded(path);
}

//=============================================================================================================
// ICP result reporting
//=============================================================================================================

void AlignWizard::setIcpResult(const QMatrix4x4& headToMri,
                               float rmseMeters,
                               const QVector<QPair<QString, float>>& residuals,
                               const QString& sourceLabel)
{
    m_haveIcpResult = true;
    m_lastIcpHeadToMri = headToMri;
    m_lastIcpRmse = rmseMeters;
    m_lastIcpResiduals = residuals;
    m_lastIcpSource = sourceLabel;
    refreshVerifyUi();
    refreshSaveUi();
    refreshDoneUi();
}

void AlignWizard::setLastSavedTrans(const QString& outPath)
{
    m_lastSavedTransPath = outPath;
    refreshDoneUi();
}
