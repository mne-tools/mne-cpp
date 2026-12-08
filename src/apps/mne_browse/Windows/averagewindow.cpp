//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     averagewindow.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @date     October, 2014
 * @version  2.1.0
 * @brief    Definition of the AverageWindow class.
 */

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "averagewindow.h"

#include <mne/base/base.h>
#include <mne/io/io.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

//*************************************************************************************************************
#include <QDate>
#include <QMenu>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTimer>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QGridLayout>
#include <QHBoxLayout>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <string>
#include <vector>

//*************************************************************************************************************
//=============================================================================================================
// Eigen INCLUDES
//=============================================================================================================


//*************************************************************************************************************
//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;

//=============================================================================================================
// AverageModel
//=============================================================================================================

AverageModel::AverageModel(QObject* parent)
: QAbstractTableModel(parent)
{
}

//=============================================================================================================

AverageModel::AverageModel(QFile& file, QObject* parent)
: QAbstractTableModel(parent)
{
    loadEvokedData(file);
}

//=============================================================================================================

int AverageModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_sets.size();
}

//=============================================================================================================

int AverageModel::columnCount(const QModelIndex& /*parent*/) const
{
    return AverageSets::columnCount;
}

//=============================================================================================================

QVariant AverageModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole && role != Qt::TextAlignmentRole) {
        return QVariant();
    }
    if (orientation == Qt::Vertical) {
        return section < m_sets.size() ? QVariant(QString("Set %1").arg(section)) : QVariant();
    }
    const std::string title = AverageSets::columnTitle(section);
    return title.empty() ? QVariant() : QVariant(QString::fromStdString(title));
}

//=============================================================================================================

QVariant AverageModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_sets.size()) {
        return QVariant();
    }
    if (role == Qt::TextAlignmentRole) {
        return QVariant(Qt::AlignHCenter | Qt::AlignVCenter);
    }
    if (role != Qt::DisplayRole) {
        return QVariant();
    }
    return QString::fromStdString(m_sets.cellText(index.row(), index.column()));
}

//=============================================================================================================

Qt::ItemFlags AverageModel::flags(const QModelIndex& /*index*/) const
{
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
}

//=============================================================================================================

bool AverageModel::loadEvokedData(QFile& file)
{
    // A file that cannot be read leaves the shown sets
    auto read = mne::read_evokeds(file.fileName().toStdU16String());
    if (!read) {
        mne::Log::warning("AverageModel: {}", read.error().what());
        return false;
    }
    return setEvokedData(*read);
}

//=============================================================================================================

bool AverageModel::setEvokedData(const mne::EvokedSet& evokedSet)
{
    beginResetModel();
    const bool loaded = m_sets.set(evokedSet);
    endResetModel();
    return reset(loaded);
}

//=============================================================================================================

bool AverageModel::saveEvokedData(QFile& file)
{
    return m_sets.save(file.fileName().toStdU16String());
}

//=============================================================================================================

const mne::Evoked* AverageModel::getEvoked(int row) const
{
    return m_sets.evoked(row);
}

//=============================================================================================================

mne::Info AverageModel::getInfo() const
{
    return m_sets.info();
}

//=============================================================================================================

bool AverageModel::isFileLoaded() const
{
    return m_sets.isLoaded();
}

//=============================================================================================================

bool AverageModel::reset(bool loaded)
{
    emit fileLoaded(loaded);
    if (loaded) {
        emit dataChanged(createIndex(0, 0), createIndex(rowCount() - 1, columnCount() - 1));
    }
    return loaded;
}

//=============================================================================================================

namespace
{

// Colours of the sets when the butterfly plot shows several
constexpr std::array<mne::viz::Color, 8> kSetColors{{{31, 119, 180},
                                                     {255, 127, 14},
                                                     {44, 160, 44},
                                                     {214, 39, 40},
                                                     {148, 103, 189},
                                                     {140, 86, 75},
                                                     {227, 119, 194},
                                                     {127, 127, 127}}};

bool matchesButterflySelection(const mne::ChannelInfo& channelInfo,
                               const QString& selectionText)
{
    if (selectionText == QLatin1String("EEG")) {
        return channelInfo.kind == FIFFV_EEG_CH;
    }

    if (channelInfo.kind != FIFFV_MEG_CH) {
        return false;
    }

    if (selectionText == QLatin1String("MEG_mag")) {
        return channelInfo.unit == FIFF_UNIT_T;
    }

    return channelInfo.unit == FIFF_UNIT_T_M;
}

std::vector<std::string> selectedButterflyChannels(const mne::Info& info,
                                                   const QString& selectionText)
{
    std::vector<std::string> channelNames;

    for (const auto& channelInfo : info.chs) {
        if (std::ranges::contains(info.bads, channelInfo.ch_name)) {
            continue;
        }

        if (matchesButterflySelection(channelInfo, selectionText)) {
            channelNames.push_back(channelInfo.ch_name);
        }
    }

    return channelNames;
}

Eigen::MatrixXd createWhitener(const mne::Covariance& covariance)
{
    if (covariance.dim <= 0) {
        return Eigen::MatrixXd();
    }

    if (covariance.diag) {
        Eigen::MatrixXd whitener = Eigen::MatrixXd::Zero(covariance.dim, covariance.dim);
        for (int i = 0; i < covariance.dim; ++i) {
            const double variance = covariance.data(i, 0);
            if (variance > 1e-30) {
                whitener(i, i) = 1.0 / std::sqrt(variance);
            }
        }

        return whitener;
    }

    if (covariance.eig.size() == 0 || covariance.eigvec.size() == 0) {
        return Eigen::MatrixXd();
    }

    Eigen::MatrixXd whitener = Eigen::MatrixXd::Zero(covariance.dim, covariance.dim);
    for (int i = 0; i < covariance.eig.size(); ++i) {
        if (covariance.eig(i) > 1e-30) {
            whitener(i, i) = 1.0 / std::sqrt(covariance.eig(i));
        }
    }

    whitener *= covariance.eigvec;
    return whitener;
}

bool whitenButterflyEvoked(mne::Evoked& evoked,
                           const mne::Covariance& covariance,
                           const WhiteningSettings& settings)
{
    if (covariance.empty() || evoked.empty() || evoked.data.rows() == 0) {
        return false;
    }

    const mne::Covariance regularizedCov =
        covariance.regularize(evoked.info,
                              settings.regMag,
                              settings.regGrad,
                              settings.regEeg,
                              settings.useProj);

    const mne::Covariance preparedCov =
        regularizedCov.prepare_noise_cov(evoked.info, evoked.info.ch_names);

    if (preparedCov.empty() || preparedCov.dim != evoked.data.rows()) {
        return false;
    }

    const Eigen::MatrixXd whitener = createWhitener(preparedCov);
    if (whitener.rows() != evoked.data.rows() || whitener.cols() != evoked.data.rows()) {
        return false;
    }

    evoked.data = whitener * evoked.data;
    return true;
}

mne::Evoked buildButterflyEvoked(const mne::Evoked& sourceEvoked,
                                 const QString& selectionText,
                                 const mne::Covariance& covariance,
                                 const WhiteningSettings& settings,
                                 bool whiten,
                                 bool* whiteningApplied)
{
    const std::vector<std::string> includeChannels = selectedButterflyChannels(sourceEvoked.info, selectionText);

    mne::Evoked displayEvoked =
        sourceEvoked.pick_channels(includeChannels, sourceEvoked.info.bads);

    bool didApplyWhitening = false;
    if (whiten) {
        didApplyWhitening = whitenButterflyEvoked(displayEvoked, covariance, settings);
    }

    if (whiteningApplied) {
        *whiteningApplied = didApplyWhitening;
    }

    return displayEvoked;
}

} // namespace


//*************************************************************************************************************
//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AverageWindow::AverageWindow(QWidget* parent, QFile& file)
: QDockWidget(parent)
, ui(new Ui::AverageWindow)
, m_pAverageLayout(std::make_shared<mne::viz::AverageLayoutFigure>())
, m_pButterfly(std::make_unique<mne::viz::ButterflyFigure>())
{
    ui->setupUi(this);
    m_pAverageLayoutView = std::make_unique<mne::viz::FigureView>(*m_pAverageLayout);
    ui->m_averageLayout->setClient(m_pAverageLayoutView.get());
    m_pButterflyView = std::make_unique<mne::viz::FigureView>(*m_pButterfly);
    ui->m_butterflyPlot->setClient(m_pButterflyView.get());
    initMVC(file);
    init();
}


//*************************************************************************************************************

AverageWindow::AverageWindow(QWidget* parent)
: QDockWidget(parent)
, ui(new Ui::AverageWindow)
, m_pAverageLayout(std::make_shared<mne::viz::AverageLayoutFigure>())
, m_pButterfly(std::make_unique<mne::viz::ButterflyFigure>())
{
    ui->setupUi(this);
    m_pAverageLayoutView = std::make_unique<mne::viz::FigureView>(*m_pAverageLayout);
    ui->m_averageLayout->setClient(m_pAverageLayoutView.get());
    m_pButterflyView = std::make_unique<mne::viz::FigureView>(*m_pButterfly);
    ui->m_butterflyPlot->setClient(m_pButterflyView.get());
    initMVC();
    init();
}


//*************************************************************************************************************

//AverageWindow::AverageWindow()
//: AverageWindow(0)
//{
//}


//*************************************************************************************************************

AverageWindow::~AverageWindow()
{
    ui->m_averageLayout->setClient(nullptr);
    ui->m_butterflyPlot->setClient(nullptr);
}


//*************************************************************************************************************

AverageModel* AverageWindow::getAverageModel()
{
    return m_pAverageModel;
}


//*************************************************************************************************************

void AverageWindow::channelSelectionManagerChanged(const std::vector<mne::viz::SensorLayout::Sensor>& sensors)
{
    // One tile per selected channel, at its layout position
    std::vector<mne::viz::AverageLayoutFigure::Channel> channels;
    channels.reserve(sensors.size());
    for (const mne::viz::SensorLayout::Sensor& sensor : sensors) {
        mne::viz::AverageLayoutFigure::Channel channel;
        channel.name = sensor.name;
        channel.number = 0;
        channel.position = sensor.position;
        channel.kind = sensor.kind;
        channel.unit = sensor.unit;
        channels.push_back(std::move(channel));
    }
    m_pAverageLayout->set_channels(std::move(channels));

    //call the onSelection function manually to replot the data for the givven average items
    onSelectionChanged(ui->m_tableView_loadedSets->selectionModel()->selection(), QItemSelection());

    m_pAverageLayoutView->fit_to_contents();
}


//*************************************************************************************************************

void AverageWindow::scaleAveragedData(const QMap<QString, double>& scaleMap)
{
    //Set the scale map received from the scale window
    std::map<int, float> newScaleMapIdx;

    newScaleMapIdx[FIFF_UNIT_T_M] = scaleMap["MEG_grad"];
    newScaleMapIdx[FIFF_UNIT_T] = scaleMap["MEG_mag"];
    newScaleMapIdx[FIFFV_REF_MEG_CH] = scaleMap["MEG_mag"];
    newScaleMapIdx[FIFFV_EEG_CH] = scaleMap["MEG_EEG"];
    newScaleMapIdx[FIFFV_EOG_CH] = scaleMap["MEG_EOG"];
    newScaleMapIdx[FIFFV_EMG_CH] = scaleMap["MEG_EMG"];
    newScaleMapIdx[FIFFV_STIM_CH] = scaleMap["MEG_STIM"];
    newScaleMapIdx[FIFFV_MISC_CH] = scaleMap["MEG_MISC"];

    m_pAverageLayout->set_scale_map(newScaleMapIdx);
    m_pButterfly->set_scale_map(newScaleMapIdx);

    // Sync spinboxes with external scale changes
    if (m_pSpinGrad)
        m_pSpinGrad->setValue(scaleMap.value("MEG_grad", 1e-10) / 1e-10);
    if (m_pSpinMag)
        m_pSpinMag->setValue(scaleMap.value("MEG_mag", 1e-11) / 1e-11);
    if (m_pSpinEEG)
        m_pSpinEEG->setValue(scaleMap.value("MEG_EEG", 1e-4) / 1e-4);
}


//*************************************************************************************************************

void AverageWindow::setMappedChannelNames(const std::vector<std::string>& mappedChannelNames)
{
    m_mappedChannelNames = mappedChannelNames;
}


//*************************************************************************************************************

void AverageWindow::setNoiseCovariance(const mne::Covariance& covariance)
{
    m_noiseCovariance = covariance;
    refreshPlots();
}


//*************************************************************************************************************

void AverageWindow::clearNoiseCovariance()
{
    m_noiseCovariance.clear();
    m_whiteningSettings.enableButterfly = false;
    m_whiteningSettings.enableLayout = false;
    refreshPlots();
}


//*************************************************************************************************************

void AverageWindow::setWhiteningSettings(const WhiteningSettings& settings)
{
    const bool layoutChanged = (settings.enableLayout != m_whiteningSettings.enableLayout);
    const bool butterflyChanged = (settings.enableButterfly != m_whiteningSettings.enableButterfly);
    const bool regChanged = (settings.regMag != m_whiteningSettings.regMag ||
                             settings.regGrad != m_whiteningSettings.regGrad ||
                             settings.regEeg != m_whiteningSettings.regEeg ||
                             settings.useProj != m_whiteningSettings.useProj);
    m_whiteningSettings = settings;
    if (layoutChanged || butterflyChanged || regChanged) {
        m_bAutoScaled = false; // re-compute scale with new whitened amplitudes
        m_bButterflyAutoScaled = false;
    }
    refreshPlots();
}


//*************************************************************************************************************

WhiteningSettings AverageWindow::whiteningSettings() const
{
    return m_whiteningSettings;
}


//*************************************************************************************************************

void AverageWindow::setButterflyWhiteningEnabled(bool enabled)
{
    if (enabled && m_noiseCovariance.empty()) {
        return;
    }

    m_whiteningSettings.enableButterfly = enabled;
    m_bAutoScaled = false; // re-compute scale with whitened amplitudes
    m_bButterflyAutoScaled = false;
    refreshPlots();
}


//*************************************************************************************************************

bool AverageWindow::isButterflyWhiteningEnabled() const
{
    return m_whiteningSettings.enableButterfly;
}

//*************************************************************************************************************

void AverageWindow::setShowGFP(bool show)
{
    m_bShowGFP = show;
    m_pButterfly->set_gfp(show);
}

//*************************************************************************************************************

bool AverageWindow::isShowGFP() const
{
    return m_bShowGFP;
}

//*************************************************************************************************************

QList<int> AverageWindow::selectedSetRows() const
{
    QList<int> rows;

    if (!ui->m_tableView_loadedSets->selectionModel()) {
        return rows;
    }

    const QModelIndexList selectedRows =
        ui->m_tableView_loadedSets->selectionModel()->selectedRows(0);

    rows.reserve(selectedRows.size());
    for (const QModelIndex& index : selectedRows) {
        rows.append(index.row());
    }

    return rows;
}

//*************************************************************************************************************

void AverageWindow::setRecomputeAvailable(bool available)
{
    if (m_pRecomputeAverageAction) {
        m_pRecomputeAverageAction->setEnabled(available);
    }
}


//*************************************************************************************************************

void AverageWindow::init()
{
    initAverageSceneView();
    initTableViewWidgets();
    initButtons();
    initComboBoxes();

    // Allow the dock widget to be resized freely when docked
    setMinimumHeight(100);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    // Re-fit views when switching tabs
    connect(ui->tabWidget, &QTabWidget::currentChanged, this, [this](int) {
        QTimer::singleShot(0, this, [this]() {
            m_pAverageLayoutView->fit_to_contents();
        });
    });
}


//*************************************************************************************************************

void AverageWindow::initMVC(QFile& file)
{
    //Setup average model
    if (file.exists())
        m_pAverageModel = new AverageModel(file, this);
    else
        m_pAverageModel = new AverageModel(this);

    //Setup average delegate
    m_pAverageDelegate = new AverageDelegate(this);
}


//*************************************************************************************************************

void AverageWindow::initMVC()
{
    m_pAverageModel = new AverageModel(this);

    //Setup average delegate
    m_pAverageDelegate = new AverageDelegate(this);
}


//*************************************************************************************************************

void AverageWindow::initTableViewWidgets()
{
    //Set average model to list widget
    ui->m_tableView_loadedSets->setModel(m_pAverageModel);
    ui->m_tableView_loadedSets->setSelectionMode(QAbstractItemView::ExtendedSelection);
    ui->m_tableView_loadedSets->setColumnHidden(5, true); //hide last column because the average model holds internal data handles here
    ui->m_tableView_loadedSets->resizeColumnsToContents();

    ui->m_tableView_loadedSets->adjustSize();

    //Connect selection of the loaded evoked files
    connect(ui->m_tableView_loadedSets->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &AverageWindow::onSelectionChanged);

    connect(m_pAverageModel, &AverageModel::fileLoaded,
            this, [this](bool loaded) {
                if (loaded) {
                    ui->m_tableView_loadedSets->resizeColumnsToContents();
                    m_pAverageLayout->set_channels({});
                    m_bAutoScaled = false;
                    m_bButterflyAutoScaled = false;
                    selectLoadedSets();
                    refreshPlots();
                } else {
                    ui->m_averageLayout->update();
                    m_pButterfly->set_channels({});
                    m_butterflyDisplayEvokeds.clear();
                }
            });

    selectLoadedSets();
}


//*************************************************************************************************************

void AverageWindow::initAverageSceneView()
{
    // Set sensible default scale map so traces are visible before the user
    // opens the Scale window.  The raw defaults in viz::default_channel_scale
    // (MAG=1e-12, GRAD=1e-15) are the unit amplitude, producing extreme
    // dScaleY values.  Here we use multiples like the defaults of
    // viz::ScalingPanel.
    std::map<int, float> defaultScaleMap;
    defaultScaleMap[FIFF_UNIT_T] = 1e-11f;   // MAG
    defaultScaleMap[FIFF_UNIT_T_M] = 1e-10f; // GRAD
    defaultScaleMap[FIFFV_EEG_CH] = 1e-4f;   // EEG
    m_pAverageLayout->set_scale_map(defaultScaleMap);

    // --- Scale controls for the 2D Layout tab ---
    // The graphics view sits in gridLayout (inside gridLayout_2 on the tab page).
    // We add scale spinboxes to gridLayout row 2.
    QGridLayout* layoutGrid = nullptr;
    if (auto* item = ui->m_averageLayout->parentWidget()->layout()) {
        // gridLayout_2 wraps gridLayout; find the inner one containing the view
        for (int i = 0; i < item->count(); ++i) {
            if (auto* nested = qobject_cast<QGridLayout*>(item->itemAt(i)->layout())) {
                // Check if this grid contains our graphics view
                for (int j = 0; j < nested->count(); ++j) {
                    if (nested->itemAt(j)->widget() == ui->m_averageLayout) {
                        layoutGrid = nested;
                        break;
                    }
                }
                if (layoutGrid)
                    break;
            }
        }
    }
    if (layoutGrid) {
        QWidget* tabPage = ui->m_averageLayout->parentWidget();

        auto makeSpinBox = [&](const QString& labelText, double defaultVal) -> QDoubleSpinBox* {
            QDoubleSpinBox* spin = new QDoubleSpinBox(tabPage);
            spin->setDecimals(2);
            spin->setRange(0.01, 100.0);
            spin->setSingleStep(0.1);
            spin->setValue(defaultVal);
            spin->setPrefix(labelText + " ×");
            spin->setFixedWidth(120);
            return spin;
        };

        m_pSpinGrad = makeSpinBox("Grad", 1.0);
        m_pSpinMag = makeSpinBox("Mag", 1.0);
        m_pSpinEEG = makeSpinBox("EEG", 1.0);

        auto scaleLayout = std::make_unique<QHBoxLayout>();
        scaleLayout->addStretch();
        scaleLayout->addWidget(m_pSpinGrad);
        scaleLayout->addWidget(m_pSpinMag);
        scaleLayout->addWidget(m_pSpinEEG);

        layoutGrid->addLayout(scaleLayout.release(), 2, 0, 1, 3);

        auto updateScales = [this]() {
            std::map<int, float> scaleMap;
            scaleMap[FIFF_UNIT_T] = static_cast<float>(m_pSpinMag->value() * 1e-11);
            scaleMap[FIFF_UNIT_T_M] = static_cast<float>(m_pSpinGrad->value() * 1e-10);
            scaleMap[FIFFV_EEG_CH] = static_cast<float>(m_pSpinEEG->value() * 1e-4);
            m_pAverageLayout->set_scale_map(scaleMap);
            m_pButterfly->set_scale_map(scaleMap);
        };

        connect(m_pSpinGrad, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, updateScales);
        connect(m_pSpinMag, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, updateScales);
        connect(m_pSpinEEG, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, updateScales);
    }

    // The butterfly plot: axes, a title and a crosshair readout, one random colour per channel
    m_pButterfly->set_axes(true);
    m_pButterfly->set_scale_map(defaultScaleMap);
    m_butterflyColors.reserve(500);
    for (int i = 0; i < 500; ++i) {
        m_butterflyColors.push_back({static_cast<std::uint8_t>(QRandomGenerator::global()->bounded(256)),
                                     static_cast<std::uint8_t>(QRandomGenerator::global()->bounded(256)),
                                     static_cast<std::uint8_t>(QRandomGenerator::global()->bounded(256))});
    }
}


//*************************************************************************************************************

void AverageWindow::initButtons()
{
    m_pComputeAverageAction = new QAction(tr("Compute evoked..."), this);
    connect(m_pComputeAverageAction, &QAction::triggered,
            this, &AverageWindow::addAverageRequested);

    m_pRecomputeAverageAction = new QAction(tr("Recompute last settings"), this);
    m_pRecomputeAverageAction->setEnabled(false);
    connect(m_pRecomputeAverageAction, &QAction::triggered,
            this, &AverageWindow::recomputeAverageRequested);

    QMenu* averageMenu = new QMenu(ui->m_toolbutton_addAverage);
    averageMenu->addAction(m_pComputeAverageAction);
    averageMenu->addAction(m_pRecomputeAverageAction);

    ui->m_toolbutton_addAverage->setMenu(averageMenu);
    ui->m_toolbutton_addAverage->setPopupMode(QToolButton::MenuButtonPopup);
    ui->m_toolbutton_addAverage->setText("+");
    ui->m_toolbutton_addAverage->setToolTip("Compute evoked responses from the current raw file, or rerun the last evoked setup.");
    connect(ui->m_toolbutton_addAverage, &QToolButton::clicked,
            this, &AverageWindow::addAverageRequested);

    connect(ui->m_pushButton_exportLayoutPlot, &QPushButton::released,
            this, &AverageWindow::exportAverageLayoutPlot);

    connect(ui->m_pushButton_exportButterflyPlot, &QPushButton::released,
            this, &AverageWindow::exportAverageButterflyPlot);
}


//*************************************************************************************************************

void AverageWindow::initComboBoxes()
{
    // Butterfly tab combo
    connect(ui->m_comboBox_channelKind, &QComboBox::currentTextChanged,
            this, [this]() {
                refreshPlots();
            });

    // 2D Layout tab combo — clear scene so it re-populates with the new channel type
    connect(ui->m_comboBox_layoutChannelKind, &QComboBox::currentTextChanged,
            this, [this]() {
                m_pAverageLayout->set_channels({});
                refreshPlots();
            });
}


//*************************************************************************************************************

void AverageWindow::onSelectionChanged(const QItemSelection& selected, const QItemSelection& deselected)
{
    Q_UNUSED(deselected);
    Q_UNUSED(selected);

    // Re-compute auto-scale for the newly selected evoked set(s)
    m_bAutoScaled = false;
    m_bButterflyAutoScaled = false;

    refreshPlots();
}


//*************************************************************************************************************

void AverageWindow::refreshPlots()
{
    QModelIndexList selectedRows;
    if (ui->m_tableView_loadedSets->selectionModel()) {
        selectedRows = ui->m_tableView_loadedSets->selectionModel()->selectedRows(0);
    }

    m_layoutDisplayEvokeds.clear();
    m_layoutDisplayEvokeds.reserve(selectedRows.size());

    for (int rowIndex = 0; rowIndex < selectedRows.size(); ++rowIndex) {
        const QModelIndex index = selectedRows.at(rowIndex);
        const mne::Evoked* sourceEvoked = m_pAverageModel->getEvoked(index.row());

        if (!sourceEvoked) {
            m_layoutDisplayEvokeds.push_back(mne::Evoked());
            continue;
        }

        mne::Evoked displayEvoked(*sourceEvoked);
        if (m_whiteningSettings.enableLayout) {
            whitenButterflyEvoked(displayEvoked, m_noiseCovariance, m_whiteningSettings);
        }

        m_layoutDisplayEvokeds.push_back(displayEvoked);
    }

    // Auto-populate layout scene if empty but evoked data is available
    if (m_pAverageLayout->channels().empty() && !selectedRows.isEmpty()) {
        populateLayoutFromEvoked(selectedRows);
    }

    // The averages of each tile, read in place from the evoked sets (column-major channels x samples)
    for (mne::viz::AverageLayoutFigure::Channel& channel : m_pAverageLayout->channels()) {
        channel.averages.clear();

        for (int u = 0; u < selectedRows.size(); ++u) {
            if (u >= std::ssize(m_layoutDisplayEvokeds)) {
                continue;
            }

            const QModelIndex index = selectedRows.at(u);
            const mne::Evoked& displayEvoked = m_layoutDisplayEvokeds.at(u);
            if (displayEvoked.empty() || displayEvoked.data.rows() == 0) {
                continue;
            }

            const Info* fiffInfo = &displayEvoked.info;
            const int channelNumber = mne::index_of(fiffInfo->ch_names, channel.name);
            if (channelNumber != -1) {
                channel.first_sample = displayEvoked.first;
                channel.kind = fiffInfo->chs.at(channelNumber).kind;
                channel.unit = fiffInfo->chs.at(channelNumber).unit;
                channel.number = channelNumber;
                channel.averages.push_back({index.data(Qt::DisplayRole).toString().toStdString(),
                                            displayEvoked.data.data() + channelNumber,
                                            static_cast<int>(displayEvoked.data.cols()),
                                            static_cast<int>(displayEvoked.data.rows())});
            }
        }
    }

    // Auto-scale: compute optimal scale from data on first load
    if (!m_bAutoScaled && !m_layoutDisplayEvokeds.empty()) {
        double maxGrad = 0, maxMag = 0, maxEEG = 0;

        for (const auto& evoked : m_layoutDisplayEvokeds) {
            if (evoked.empty() || evoked.data.rows() == 0)
                continue;
            const auto& info = evoked.info;
            for (int ch = 0; ch < std::ssize(info.chs) && ch < evoked.data.rows(); ++ch) {
                if (std::ranges::contains(info.bads, info.chs[ch].ch_name))
                    continue;
                double maxVal = evoked.data.row(ch).cwiseAbs().maxCoeff();
                if (info.chs[ch].kind == FIFFV_MEG_CH) {
                    if (info.chs[ch].unit == FIFF_UNIT_T_M)
                        maxGrad = qMax(maxGrad, maxVal);
                    else
                        maxMag = qMax(maxMag, maxVal);
                } else if (info.chs[ch].kind == FIFFV_EEG_CH) {
                    maxEEG = qMax(maxEEG, maxVal);
                }
            }
        }

        // Set scale to ~1.4× the max to fill ~70% of item height
        std::map<int, float> autoScale;
        autoScale[FIFF_UNIT_T_M] = maxGrad > 0 ? static_cast<float>(maxGrad * 1.4) : 1e-10f;
        autoScale[FIFF_UNIT_T] = maxMag > 0 ? static_cast<float>(maxMag * 1.4) : 1e-11f;
        autoScale[FIFFV_EEG_CH] = maxEEG > 0 ? static_cast<float>(maxEEG * 1.4) : 1e-4f;
        m_pAverageLayout->set_scale_map(autoScale);
        m_pButterfly->set_scale_map(autoScale);

        // Update spinboxes to reflect auto-scaled values
        if (m_pSpinGrad)
            m_pSpinGrad->setValue(autoScale[FIFF_UNIT_T_M] / 1e-10);
        if (m_pSpinMag)
            m_pSpinMag->setValue(autoScale[FIFF_UNIT_T] / 1e-11);
        if (m_pSpinEEG)
            m_pSpinEEG->setValue(autoScale[FIFFV_EEG_CH] / 1e-4);

        m_bAutoScaled = true;
    }

    m_pAverageLayout->refresh();
    m_pAverageLayoutView->fit_to_contents();

    // The butterfly plot reads the channels of the chosen kind of every selected set from display evokeds it owns
    const QString channelKind = ui->m_comboBox_channelKind->currentText();
    const fiff_int_t setKind = channelKind == QLatin1String("EEG") ? FIFFV_EEG_CH : FIFFV_MEG_CH;
    const fiff_int_t setUnit = channelKind == QLatin1String("MEG_grad") ? FIFF_UNIT_T_M : FIFF_UNIT_T;

    m_butterflyDisplayEvokeds.clear();
    m_butterflyDisplayEvokeds.reserve(static_cast<std::size_t>(selectedRows.size()));
    std::vector<std::string> setNames;
    setNames.reserve(static_cast<std::size_t>(selectedRows.size()));
    double bfMaxGrad = 0, bfMaxMag = 0, bfMaxEEG = 0;

    for (int i = 0; i < selectedRows.size(); ++i) {
        QModelIndex index = selectedRows.at(i);
        QString setName = m_pAverageModel->data(m_pAverageModel->index(index.row(), 0), Qt::DisplayRole).toString();
        const mne::Evoked* sourceEvoked = m_pAverageModel->getEvoked(index.row());

        if (!sourceEvoked) {
            continue;
        }

        bool whiteningApplied = false;
        mne::Evoked displayEvoked = buildButterflyEvoked(*sourceEvoked,
                                                         channelKind,
                                                         m_noiseCovariance,
                                                         m_whiteningSettings,
                                                         m_whiteningSettings.enableButterfly,
                                                         &whiteningApplied);

        if (displayEvoked.data.rows() == 0 || displayEvoked.data.cols() == 0) {
            continue;
        }

        // Collect max amplitudes for butterfly auto-scale
        if (!m_bButterflyAutoScaled) {
            const auto& info = displayEvoked.info;
            for (int ch = 0; ch < std::ssize(info.chs) && ch < displayEvoked.data.rows(); ++ch) {
                if (std::ranges::contains(info.bads, info.chs[ch].ch_name))
                    continue;
                double maxVal = displayEvoked.data.row(ch).cwiseAbs().maxCoeff();
                if (info.chs[ch].kind == FIFFV_MEG_CH) {
                    if (info.chs[ch].unit == FIFF_UNIT_T_M)
                        bfMaxGrad = qMax(bfMaxGrad, maxVal);
                    else
                        bfMaxMag = qMax(bfMaxMag, maxVal);
                } else if (info.chs[ch].kind == FIFFV_EEG_CH) {
                    bfMaxEEG = qMax(bfMaxEEG, maxVal);
                }
            }
        }

        if (whiteningApplied) {
            setName.append(" [whitened]");
        }

        setNames.push_back(setName.toStdString());
        m_butterflyDisplayEvokeds.push_back(std::move(displayEvoked));
    }

    // One row per good channel of the chosen kind, with the averages of every set; a single set is coloured per
    // channel, several sets per set
    const bool singleSet = m_butterflyDisplayEvokeds.size() == 1;
    std::vector<mne::viz::ButterflyFigure::Channel> butterflyChannels;
    std::map<std::string, std::size_t> butterflyRows;
    for (std::size_t set = 0; set < m_butterflyDisplayEvokeds.size(); ++set) {
        const mne::Evoked& evoked = m_butterflyDisplayEvokeds[set];
        const Info& info = evoked.info;
        for (int ch = 0; ch < std::ssize(info.chs) && ch < evoked.data.rows(); ++ch) {
            const ChannelInfo& channelInfo = info.chs[static_cast<std::size_t>(ch)];
            const bool matches = setKind == FIFFV_EEG_CH ? channelInfo.kind == FIFFV_EEG_CH
                                                         : channelInfo.kind == FIFFV_MEG_CH && channelInfo.unit == setUnit;
            if (!matches || std::ranges::contains(info.bads, channelInfo.ch_name)) {
                continue;
            }
            const auto [row, added] = butterflyRows.try_emplace(channelInfo.ch_name, butterflyChannels.size());
            if (added) {
                mne::viz::ButterflyFigure::Channel channel;
                channel.kind = channelInfo.kind;
                channel.unit = channelInfo.unit;
                if (singleSet) {
                    channel.color = m_butterflyColors[static_cast<std::size_t>(ch) % m_butterflyColors.size()];
                }
                butterflyChannels.push_back(std::move(channel));
            }
            butterflyChannels[row->second].averages.push_back({setNames[set], evoked.data.data() + ch,
                                                               static_cast<int>(evoked.data.cols()),
                                                               static_cast<int>(evoked.data.rows())});
        }
    }

    std::map<std::string, bool> activation;
    std::map<std::string, mne::viz::Color> setColors;
    for (std::size_t set = 0; set < setNames.size(); ++set) {
        activation[setNames[set]] = true;
        if (!singleSet) {
            setColors[setNames[set]] = kSetColors[set % kSetColors.size()];
        }
    }

    mne::viz::ButterflyFigure::Timing timing;
    if (!m_butterflyDisplayEvokeds.empty()) {
        const mne::Evoked& first = m_butterflyDisplayEvokeds.front();
        timing.samples = static_cast<int>(first.data.cols());
        timing.pre_stim_samples = std::max(0, -first.first);
        timing.sfreq = static_cast<float>(first.info.sfreq);
        if (first.baseline.first < first.baseline.second) {
            timing.baseline_from = first.baseline.first;
            timing.baseline_to = first.baseline.second;
        }
    }
    timing.time_spacers = false;

    std::vector<int> rows(butterflyChannels.size());
    std::iota(rows.begin(), rows.end(), 0);
    std::string title;
    for (const std::string& name : setNames) {
        title += (title.empty() ? "" : ", ") + name;
    }

    m_pButterfly->set_channels(std::move(butterflyChannels));
    m_pButterfly->set_selected_channels(std::move(rows));
    m_pButterfly->set_modality_map({{"GRAD", setKind == FIFFV_MEG_CH && setUnit == FIFF_UNIT_T_M},
                                    {"MAG", setKind == FIFFV_MEG_CH && setUnit == FIFF_UNIT_T},
                                    {"EEG", setKind == FIFFV_EEG_CH}});
    m_pButterfly->set_average_activation(std::move(activation));
    m_pButterfly->set_average_colors(std::move(setColors));
    m_pButterfly->set_timing(timing);
    m_pButterfly->set_title(title);
    m_pButterfly->set_gfp(m_bShowGFP);

    // Apply butterfly-specific auto-scale from the (possibly whitened) display data
    if (!m_bButterflyAutoScaled && (bfMaxGrad > 0 || bfMaxMag > 0 || bfMaxEEG > 0)) {
        std::map<int, float> bfAutoScale;
        bfAutoScale[FIFF_UNIT_T_M] = static_cast<float>(bfMaxGrad > 0 ? bfMaxGrad * 1.4 : 4e-11);
        bfAutoScale[FIFF_UNIT_T] = static_cast<float>(bfMaxMag > 0 ? bfMaxMag * 1.4 : 1.2e-12);
        bfAutoScale[FIFFV_EEG_CH] = static_cast<float>(bfMaxEEG > 0 ? bfMaxEEG * 1.4 : 30e-6);
        m_pButterfly->set_scale_map(std::move(bfAutoScale));
        m_bButterflyAutoScaled = true;
    } else if (m_pSpinGrad && m_pSpinMag && m_pSpinEEG) {
        // Re-apply the current layout scale
        std::map<int, float> bfScale;
        bfScale[FIFF_UNIT_T_M] = static_cast<float>(m_pSpinGrad->value() * 1e-10);
        bfScale[FIFF_UNIT_T] = static_cast<float>(m_pSpinMag->value() * 1e-11);
        bfScale[FIFFV_EEG_CH] = static_cast<float>(m_pSpinEEG->value() * 1e-4);
        m_pButterfly->set_scale_map(std::move(bfScale));
    }
}


//*************************************************************************************************************

void AverageWindow::selectLoadedSets()
{
    if (!ui->m_tableView_loadedSets->selectionModel() || m_pAverageModel->rowCount() <= 0) {
        return;
    }

    const QModelIndex first = m_pAverageModel->index(0, 0, QModelIndex());
    const QModelIndex last = m_pAverageModel->index(m_pAverageModel->rowCount() - 1, 0, QModelIndex());
    const QItemSelection selection(first, last);

    ui->m_tableView_loadedSets->selectionModel()->clearSelection();
    ui->m_tableView_loadedSets->selectionModel()->select(selection,
                                                         QItemSelectionModel::Select | QItemSelectionModel::Rows);
    ui->m_tableView_loadedSets->selectionModel()->setCurrentIndex(first,
                                                                  QItemSelectionModel::Current | QItemSelectionModel::Rows);
}


//*************************************************************************************************************

bool AverageWindow::populateLayoutFromEvoked(const QModelIndexList& selectedRows)
{
    const mne::Evoked* firstEvoked = nullptr;
    for (int i = 0; i < selectedRows.size(); ++i) {
        firstEvoked = m_pAverageModel->getEvoked(selectedRows.at(i).row());
        if (firstEvoked && !firstEvoked->empty())
            break;
    }
    if (!firstEvoked)
        return false;

    // Determine which channel type to show based on the layout combo box
    const QString selectionText = ui->m_comboBox_layoutChannelKind->currentText();
    const bool showAll = (selectionText == QLatin1String("All"));

    fiff_int_t filterKind = FIFFV_MEG_CH;
    fiff_int_t filterUnit = FIFF_UNIT_T_M; // gradiometers by default
    if (selectionText == QLatin1String("MEG_mag")) {
        filterKind = FIFFV_MEG_CH;
        filterUnit = FIFF_UNIT_T;
    } else if (selectionText == QLatin1String("EEG")) {
        filterKind = FIFFV_EEG_CH;
        filterUnit = 0; // not used for EEG
    }

    std::vector<mne::viz::AverageLayoutFigure::Channel> channels;
    const mne::Info& info = firstEvoked->info;
    for (int ch = 0; ch < std::ssize(info.chs); ++ch) {
        const mne::ChannelInfo& chInfo = info.chs[ch];

        if (!showAll) {
            if (chInfo.kind != filterKind)
                continue;
            // For MEG, also filter by unit (magnetometer vs gradiometer)
            if (filterKind == FIFFV_MEG_CH && chInfo.unit != filterUnit)
                continue;
        } else {
            // In "All" mode, accept MEG and EEG data channels
            if (chInfo.kind != FIFFV_MEG_CH && chInfo.kind != FIFFV_EEG_CH)
                continue;
        }

        mne::viz::AverageLayoutFigure::Channel channel;
        channel.name = chInfo.ch_name;
        channel.number = ch;
        channel.kind = chInfo.kind;
        channel.unit = chInfo.unit;
        // Project 3D coil/electrode position to 2D
        channel.position = {chInfo.chpos.r0(0), chInfo.chpos.r0(1)};
        channels.push_back(std::move(channel));
    }

    if (channels.empty())
        return false;

    // ── Separate co-located channels (e.g. planar grad pairs, or
    //    mag+grad triplets in "All" mode) by applying small offsets ──
    // Group channels that share the same position (within 1mm tolerance)
    // The offset is applied AFTER normalization so it works in item-grid units.
    const double posTol = 1e-3; // 1mm in metres
    struct ColocGroup
    {
        QVector<int> indices;
    };
    QVector<ColocGroup> colocGroups;
    QVector<bool> handled(static_cast<qsizetype>(channels.size()), false);
    for (int i = 0; i < std::ssize(channels); ++i) {
        if (handled[i])
            continue;

        ColocGroup group;
        group.indices.append(i);
        for (int j = i + 1; j < std::ssize(channels); ++j) {
            if (handled[j])
                continue;
            double dx = channels[j].position.x - channels[i].position.x;
            double dy = channels[j].position.y - channels[i].position.y;
            if (std::sqrt(dx * dx + dy * dy) < posTol) {
                group.indices.append(j);
                handled[j] = true;
            }
        }
        handled[i] = true;

        if (group.indices.size() > 1) {
            // Sort within group: magnetometer first, then grads by name
            std::sort(group.indices.begin(), group.indices.end(), [&](int a, int b) {
                int unitA = channels[a].unit;
                int unitB = channels[b].unit;
                if (unitA != unitB)
                    return unitA < unitB;
                return channels[a].name < channels[b].name;
            });
            colocGroups.append(group);
        }
    }

    // Normalize positions so that items don't overlap when
    // repaintSelectionItems multiplies by 160.  Raw r0 values are in
    // metres (range ~±0.12 for MEG), giving scene coords far smaller
    // than the 120-pixel item width.
    double xMin = 1e10, xMax = -1e10, yMin = 1e10, yMax = -1e10;
    for (const auto& channel : channels) {
        const mne::viz::Point& p = channel.position;
        if (p.x < xMin)
            xMin = p.x;
        if (p.x > xMax)
            xMax = p.x;
        if (p.y < yMin)
            yMin = p.y;
        if (p.y > yMax)
            yMax = p.y;
    }
    double xRange = xMax - xMin;
    double yRange = yMax - yMin;
    double maxRange = qMax(xRange, yRange);
    if (maxRange > 1e-10) {
        double nSide = std::ceil(std::sqrt(
            static_cast<double>(channels.size())));
        double targetRange = nSide * 1.5;
        double scale = targetRange / maxRange;
        double xCenter = (xMin + xMax) / 2.0;
        double yCenter = (yMin + yMax) / 2.0;
        for (int p = 0; p < std::ssize(channels); ++p) {
            mne::viz::Point& pt = channels[p].position;
            pt = {(pt.x - xCenter) * scale, (pt.y - yCenter) * scale};
        }
    }

    // Apply co-location offsets in normalized coordinates
    // Distribute co-located channels on a small circle around their center
    for (const auto& group : colocGroups) {
        const double radius = 0.35; // ~56px in scene, enough to separate 120px items
        int n = group.indices.size();
        // Compute group center
        double cx = 0, cy = 0;
        for (int k = 0; k < n; ++k) {
            cx += channels[group.indices[k]].position.x;
            cy += channels[group.indices[k]].position.y;
        }
        cx /= n;
        cy /= n;
        for (int k = 0; k < n; ++k) {
            double angle = 2.0 * std::numbers::pi * k / n - std::numbers::pi / 2.0; // Start from top
            channels[group.indices[k]].position = {cx + radius * std::cos(angle), cy + radius * std::sin(angle)};
        }
    }

    m_pAverageLayout->set_channels(std::move(channels));
    return true;
}


//*************************************************************************************************************

void AverageWindow::exportAverageLayoutPlot()
{
    exportFigure(QStringLiteral("Save average plot"), QStringLiteral("AveragePlot"),
                 m_pAverageLayoutView->picture(ui->m_averageLayout->width(), ui->m_averageLayout->height()));
}


//*************************************************************************************************************

void AverageWindow::exportAverageButterflyPlot()
{
    exportFigure(QStringLiteral("Save butterfly plot"), QStringLiteral("ButterflyPlot"),
                 m_pButterflyView->picture(ui->m_butterflyPlot->width(), ui->m_butterflyPlot->height()));
}


//*************************************************************************************************************

void AverageWindow::exportFigure(const QString& caption, const QString& name, const mne::viz::DisplayList& figure)
{
    // Open file dialog
    QDate date;
    QString selectedFilter;
    QString fileName = QFileDialog::getSaveFileName(this,
                                                    caption,
                                                    QString("%1/%2_%3_%4_%5").arg(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)).arg(date.currentDate().year()).arg(date.currentDate().month()).arg(date.currentDate().day()).arg(name),
                                                    tr("Vector graphic(*.svg);;Images (*.png)"),
                                                    &selectedFilter);
    if (fileName.isEmpty()) {
        return;
    }
    if (!fileName.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive) && !fileName.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive)) {
        fileName += selectedFilter.contains(QStringLiteral("png")) ? QStringLiteral(".png") : QStringLiteral(".svg");
    }

    // The plot at its size on screen, as vector graphics or an image
    if (const auto written = mne::viz::FigureWriter::write(figure, fileName.toStdU16String()); !written) {
        mne::Log::warning("{}", written.error().what());
    }
}


//*************************************************************************************************************

void AverageWindow::resizeEvent(QResizeEvent* event)
{
    Q_UNUSED(event);

    m_pAverageLayoutView->fit_to_contents();
}
