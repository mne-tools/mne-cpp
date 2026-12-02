//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     tmsi.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     September, 2013
 * @brief    Contains the implementation of the TMSI class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "tmsi.h"

#include <mne/acq/devices/device_schemes.h>
#include <mne/acq/fiff/stream_info_conversion.h>
#include <mne/base/string_utils.h>
#include <mne/base/thread_pool.h>
#include <mne/channels/asa_electrode_reader.h>
#include <mne/io/io.h>
#include <scMeas/realtimemultisamplearray.h>

#if defined(_WIN32)
#include <windows.h>
#endif

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <format>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace TMSIPLUGIN;
using namespace mne::scan;
using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

namespace
{

constexpr int kBeepCode = 252;

void beep()
{
#if defined(_WIN32)
    mne::ThreadPool::global().submit([] { Beep(450, 700); });
#else
    QMetaObject::invokeMethod(qApp, [] { QApplication::beep(); }, Qt::QueuedConnection);
#endif
}

} // anonymous namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TMSI::TMSI()
{
    // Create record file option action bar item/button
    m_pActionSetupProject = new QAction(QIcon(":/images/database.png"), tr("Setup project"), this);
    m_pActionSetupProject->setStatusTip(tr("Setup project"));
    connect(m_pActionSetupProject, &QAction::triggered, this, &TMSI::showSetupProjectDialog);
    addPluginAction(m_pActionSetupProject);

    // Create impedance action bar item/button
    m_pActionImpedance = new QAction(QIcon(":/images/impedances.png"), tr("Check impedance values"), this);
    m_pActionImpedance->setStatusTip(tr("Check impedance values"));
    connect(m_pActionImpedance, &QAction::triggered, this, &TMSI::showImpedanceDialog);
    addPluginAction(m_pActionImpedance);
}

//=============================================================================================================

TMSI::~TMSI()
{
    //If the program is closed while the sampling is in process
    if (this->isRunning()) {
        this->stop();
    }
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> TMSI::clone() const
{
    auto pTMSIClone = QSharedPointer<TMSI>::create();
    return pTMSIClone;
}

//=============================================================================================================

void TMSI::init()
{
    m_pRMTSA_TMSI = PluginOutputData<RealTimeMultiSampleArray>::create(this, "TMSI", "EEG output data");
    m_pRMTSA_TMSI->measurementData()->setName(this->getName()); //Provide name to auto store widget settings

    m_outputConnectors.append(m_pRMTSA_TMSI);

    m_sElcFilePath = QCoreApplication::applicationDirPath() + "/../resources/general/3DLayouts/standard_waveguard128_duke.elc";
}

//=============================================================================================================

void TMSI::unload()
{
}

//=============================================================================================================

std::string TMSI::uri() const
{
    return std::format("tmsi://?rate={}&channels={}&average={}&simulate={}", m_iSamplingFreq, m_iNumberOfChannels,
                       m_bUseCommonAverage ? 1 : 0, m_bSimulate ? 1 : 0);
}

//=============================================================================================================

void TMSI::applyElectrodeLayout(Info& info) const
{
    // Only works for ANT Neuro Waveguard Duke caps
    const auto layout = mne::ASAElectrodeReader::read_elc(mne::path_from_utf8(m_sElcFilePath.toStdString()));
    if (!layout) {
        Log::warning("[TMSI] Cannot read the electrode positions in {}", m_sElcFilePath.toStdString());
        return;
    }

    // The .elc positions are turned by 90 degrees against RAS
    const Matrix3d rotation = AngleAxisd(std::numbers::pi / 2, Vector3d::UnitZ()).toRotationMatrix();
    std::vector<Vector3d> positions = mne::electrode_positions(*layout);
    Vector3d center = Vector3d::Zero();
    for (Vector3d& r : positions) {
        r = rotation * r;
        center += r;
    }
    if (!positions.empty()) {
        center /= static_cast<double>(positions.size());
    }

    DigPointSet dig;
    // Fiducials approximated from the electrodes next to them: LE2, Z1, RE2 lowered by 1, 6 and 1 cm
    const std::vector<std::tuple<const char*, int, double>> cardinals = {{"LE2", FIFFV_POINT_LPA, 0.01},
                                                                         {"Z1", FIFFV_POINT_NASION, 0.06},
                                                                         {"RE2", FIFFV_POINT_RPA, 0.01}};
    for (const auto& [name, ident, drop] : cardinals) {
        const auto it = std::find(layout->ch_names.begin(), layout->ch_names.end(), name);
        if (it == layout->ch_names.end()) {
            Log::warning("[TMSI] {} not found. Check the loaded layout.", name);
            continue;
        }
        DigPoint point;
        point.kind = FIFFV_POINT_CARDINAL;
        point.ident = ident;
        const Vector3d r = positions[static_cast<std::size_t>(it - layout->ch_names.begin())] - Vector3d(0.0, 0.0, drop);
        for (int k = 0; k < 3; ++k) {
            point.r[k] = static_cast<float>(r[k]);
        }
        dig.push_back(point);
    }

    std::size_t electrode = 0;
    for (std::size_t c = 0; c < info.chs.size() && electrode < positions.size(); ++c) {
        ChannelInfo& ch = info.chs[c];
        if (ch.kind != FIFFV_EEG_CH) {
            continue;
        }
        const Vector3d& r = positions[electrode];
        ch.ch_name = "EEG " + layout->ch_names[electrode];
        info.ch_names[c] = ch.ch_name;
        ch.coord_frame = FIFFV_COORD_HEAD;
        ch.chpos.coil_type = FIFFV_COIL_EEG;
        for (int k = 0; k < 3; ++k) {
            ch.eeg_loc(k, 0) = r[k];
            ch.eeg_loc(k, 1) = center[k];
            ch.chpos.r0[k] = static_cast<float>(r[k]);
            ch.chpos.ex[k] = static_cast<float>(center[k]);
        }
        ch.chpos.ey << 0.0f, 1.0f, 0.0f;
        ch.chpos.ez << 0.0f, 0.0f, 1.0f;

        DigPoint point;
        point.kind = FIFFV_POINT_EEG;
        point.ident = static_cast<int>(electrode);
        for (int k = 0; k < 3; ++k) {
            point.r[k] = static_cast<float>(r[k]);
        }
        dig.push_back(point);
        ++electrode;
    }
    info.dig = std::move(dig);
}

//=============================================================================================================

bool TMSI::start()
{
    mne::registerTmsiScheme();
    auto device = mne::AcquisitionDevice::open(uri());
    if (!device) {
        Log::warning("[TMSI::start] {}", QString::fromStdString(device.error().text()).toStdString());
        return false;
    }
    m_device = std::move(*device);
    if (m_bCheckImpedances) {
        QThread::start();
        return true;
    }

    auto fiffInfo = mne::toInfo(*m_device.stream().info());
    auto reader = m_device.stream().reader(mne::StreamReader::ReadMode::Lossless);
    if (!fiffInfo || !reader) {
        Log::warning("[TMSI::start] {}", QString::fromStdString((fiffInfo ? reader.error() : fiffInfo.error()).text()).toStdString());
        m_device.close();
        return false;
    }
    applyElectrodeLayout(*fiffInfo);
    m_iStimRow = -1;
    for (std::size_t c = 0; c < fiffInfo->chs.size() && m_iStimRow < 0; ++c) {
        if (fiffInfo->chs[c].kind == FIFFV_STIM_CH) {
            m_iStimRow = static_cast<int>(c);
        }
    }

    //The user can change the channels between runs, so the measurement is set up here and not in init()
    m_pRMTSA_TMSI->measurementData()->initFromInfo(std::make_shared<Info>(std::move(*fiffInfo)));
    m_pRMTSA_TMSI->measurementData()->setMultiArraySize(1);

    if (mne::StreamError e = m_device.start(); !e.ok()) {
        Log::warning("[TMSI::start] {}", QString::fromStdString(e.text()).toStdString());
        m_device.close();
        return false;
    }
    m_reader = std::move(*reader);

    if (m_bBeepTrigger) {
        m_qTimerTrigger.start();
    }
    m_pTmsiManualAnnotationWidget = QSharedPointer<TMSIManualAnnotationWidget>(new TMSIManualAnnotationWidget(this));
    if (m_bUseKeyboardTrigger) {
        m_pTmsiManualAnnotationWidget->initGui();
        m_pTmsiManualAnnotationWidget->show();
    }

    QThread::start();
    return true;
}

//=============================================================================================================

bool TMSI::stop()
{
    requestInterruption();
    wait();

    m_reader = mne::StreamReader();
    m_device.close();

    // Clear all data in the buffer connected to displays and other plugins
    m_pRMTSA_TMSI->measurementData()->clear();

    if (m_pTmsiManualAnnotationWidget) {
        m_pTmsiManualAnnotationWidget->hide();
    }

    return true;
}

//=============================================================================================================

AbstractPlugin::PluginType TMSI::getType() const
{
    return _ISensor;
}

//=============================================================================================================

QString TMSI::getName() const
{
    return "TMSI";
}

//=============================================================================================================

QWidget* TMSI::setupWidget()
{
    TMSISetupWidget* widget = new TMSISetupWidget(this); //widget is later destroyed by CentralWidget - so it has to be created everytime new

    //init properties dialog
    widget->initGui();

    return widget;
}

//=============================================================================================================

void TMSI::setKeyboardTriggerType(int type)
{
    m_iTriggerType = type;
}

//=============================================================================================================

void TMSI::run()
{
    const std::size_t channels = m_device.stream().info()->channelCount();

    if (m_bCheckImpedances) {
        while (!isInterruptionRequested()) {
            const auto impedances = m_device.measureImpedances(std::chrono::seconds(5));
            if (!impedances) {
                Log::warning("[TMSI::run] {}", QString::fromStdString(impedances.error().text()).toStdString());
                return;
            }
            // Electrode i of the cap is ExG input i, and the ExG inputs lead the stream
            VectorXd ohms = VectorXd::Zero(static_cast<Index>(impedances->size()));
            for (const mne::ElectrodeImpedance& impedance : *impedances) {
                if (impedance.channel < impedances->size()) {
                    ohms[static_cast<Index>(impedance.channel)] = impedance.ohms;
                }
            }
            if (m_pTmsiImpedanceWidget) {
                TMSIImpedanceWidget* widget = m_pTmsiImpedanceWidget.data();
                QMetaObject::invokeMethod(widget, [widget, ohms] { widget->updateGraphicScene(ohms); }, Qt::QueuedConnection);
            }
            QThread::msleep(200);
        }
        return;
    }

    MatrixXd block(static_cast<Index>(channels), m_iSamplesPerBlock);
    while (!isInterruptionRequested()) {
        const auto read = m_reader.read(mne::StridedMatrixRef<double>::columnMajor(block.data(), channels, static_cast<std::size_t>(block.cols())),
                                        std::chrono::milliseconds(100));
        if (!read) {
            if (read.error() == mne::StreamErrorCode::Timeout || read.error() == mne::StreamErrorCode::Overrun) {
                continue;
            }
            Log::warning("[TMSI::run] {}", QString::fromStdString(read.error().text()).toStdString());
            return;
        }
        if (m_iStimRow >= 0) {
            // Triggers of this computer go to the last sample of the block, where the subject sees them
            if (m_bBeepTrigger && m_qTimerTrigger.elapsed() >= m_iTriggerInterval) {
                beep();
                block(m_iStimRow, block.cols() - 1) = kBeepCode;
                m_qTimerTrigger.restart();
            }
            if (const int code = m_iTriggerType.exchange(0); m_bUseKeyboardTrigger && code != 0) {
                block(m_iStimRow, block.cols() - 1) = code;
            }
        }
        m_pRMTSA_TMSI->measurementData()->setValue(block);
    }
}

//=============================================================================================================

void TMSI::showImpedanceDialog()
{
    // Open Impedance dialog only if no sampling process is active
    if (!this->isRunning()) {
        if (m_pTmsiImpedanceWidget == nullptr) {
            m_pTmsiImpedanceWidget = QSharedPointer<TMSIImpedanceWidget>(new TMSIImpedanceWidget(this));
        }

        if (!m_pTmsiImpedanceWidget->isVisible()) {
            m_pTmsiImpedanceWidget->setWindowTitle("MNE Scan - Measure impedances");
            m_pTmsiImpedanceWidget->show();
            m_pTmsiImpedanceWidget->raise();
        }

        m_pTmsiImpedanceWidget->initGraphicScene();
    }
}

//=============================================================================================================

void TMSI::showSetupProjectDialog()
{
    // Open setup project widget
    if (m_pTmsiSetupProjectWidget == nullptr) {
        m_pTmsiSetupProjectWidget = QSharedPointer<TMSISetupProjectWidget>(new TMSISetupProjectWidget(this));
    }

    if (!m_pTmsiSetupProjectWidget->isVisible()) {
        m_pTmsiSetupProjectWidget->setWindowTitle("TMSI EEG Connector - Setup project");
        m_pTmsiSetupProjectWidget->initGui();
        m_pTmsiSetupProjectWidget->show();
        m_pTmsiSetupProjectWidget->raise();
    }
}

//=============================================================================================================

QString TMSI::getBuildInfo()
{
    return QString(TMSIPLUGIN::buildDateTime()) + QString(" - ") + QString(TMSIPLUGIN::buildHash());
}
