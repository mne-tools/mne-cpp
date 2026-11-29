//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     lsladapter.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>
 * @since    0.1.0
 * @date     February, 2019
 * @brief    Contains the definition of the LSLAdapter class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "lsladapter.h"

#include "lsladapterproducer.h"
#include "FormFiles/lsladaptersetup.h"
#include <mne/fiff/fiff.h>
#include <scMeas/realtimemultisamplearray.h>
#include <mne/base/thread_pool.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QListWidgetItem>
#include <QPointer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace LSLADAPTERPLUGIN;
using namespace mne::scan;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

LSLAdapter::LSLAdapter()
: AbstractSensor()
, m_fSamplingFrequency(-1.0f)
, m_iNumberChannels(-1)
, m_iOutputBlockSize(100)
, m_pFiffInfo(std::make_shared<FiffInfo>())
, m_pRTMSA(PluginOutputData<RealTimeMultiSampleArray>::create(this, "LSL Adapter", "LSL stream data"))
, m_vAvailableStreams()
, m_currentStream()
, m_bHasValidStream(false)
, m_producerThread()
, m_pProducer(std::make_unique<LSLAdapterProducer>(m_pRTMSA, m_iOutputBlockSize))
{
    // would be better to do this on a single occasion
    qRegisterMetaType<mne::stream_info>();
    qRegisterMetaType<QVector<mne::stream_info>>("QVector<mne::stream_info>");
}

//=============================================================================================================

LSLAdapter::~LSLAdapter()
{
    // The producer lives on m_producerThread; once that has finished, m_pProducer deletes it here.
    m_pProducer->stop();
    m_producerThread.quit();
    m_producerThread.wait();
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> LSLAdapter::clone() const
{
    return QSharedPointer<LSLAdapter>::create();
}

//=============================================================================================================

void LSLAdapter::init()
{
    // move producer to thread and connect a few synchronization points
    m_pProducer->moveToThread(&m_producerThread);
    connect(&m_producerThread, &QThread::started,
            m_pProducer.get(), &LSLAdapterProducer::readStream);
    connect(m_pProducer.get(), &LSLAdapterProducer::finished,
            &m_producerThread, &QThread::quit, Qt::DirectConnection); // apparently a direct connection is needed in order to avoid a crash upon 'stop'

    // make RTMSA accessible
    m_pRTMSA->measurementData()->setName(this->getName());
    m_outputConnectors.append(m_pRTMSA);

    // try to start background scan for available LSL streams
    onRefreshAvailableStreams();

    // load filtering settings etc.
}

//=============================================================================================================

void LSLAdapter::unload()
{
    // stop producer
    m_pProducer->stop();
    m_producerThread.quit();
    m_producerThread.wait();

    // save filtering settings etc.
}

//=============================================================================================================

bool LSLAdapter::start()
{
    //    // check if the thread is already or still running.
    //    // this can happen if the start button is pressed immediately after the stop button was pressed.
    //    // in this case the stopping process is not finished yet but the start process is initiated.
    //    if(this->isRunning()) {
    //        this->wait();
    //    }

    if (m_bHasValidStream) {
        prepareFiffInfo(m_currentStream);

        // set the channel size of the RTMSA - this needs to be done here and NOT in the init() function because the user can change the number of channels during runtime
        m_pRTMSA->measurementData()->initFromFiffInfo(m_pFiffInfo);
        m_pRTMSA->measurementData()->setMultiArraySize(1);
        m_pRTMSA->measurementData()->setVisibility(true);

        // start producer
        m_pProducer->setOutputBlockSize(m_iOutputBlockSize);
        m_pProducer->setStreamInfo(m_currentStream);
        m_producerThread.start();

        return true;
    } else {
        Log::debug("[LSLAdapter::start] No valid stream !");
        return false;
    }
}

//=============================================================================================================

bool LSLAdapter::stop()
{
    // Clear all data in the buffer connected to displays and other plugins
    m_pRTMSA->measurementData()->clear();

    // stop the producer and wait for it
    m_pProducer->stop();
    m_producerThread.wait();

    return true;
}

//=============================================================================================================

QWidget* LSLAdapter::setupWidget()
{
    // apparently the widget may get deleted during runtime,
    // so we have to return a new one everytime this method is called
    auto temp = std::make_unique<LSLAdapterSetup>(m_iOutputBlockSize);
    connect(temp.get(), &LSLAdapterSetup::refreshAvailableStreams, this, &LSLAdapter::onRefreshAvailableStreams);
    connect(temp.get(), &LSLAdapterSetup::streamSelectionChanged, this, &LSLAdapter::onStreamSelectionChanged);
    connect(temp.get(), &LSLAdapterSetup::blockSizeChanged, this, &LSLAdapter::onBlockSizeChanged);
    connect(this, &LSLAdapter::updatedAvailableLSLStreams, temp.get(), &LSLAdapterSetup::onLSLScanResults);

    // check if we have some information about previously available lsl streams:
    if (m_vAvailableStreams.isEmpty() == false && m_bHasValidStream) {
        // let the widget display potentially outdated info, until the background thread for stream scanning will return
        temp->onLSLScanResults(m_vAvailableStreams, m_currentStream);
    }

    // try to start background scan for available LSL streams
    onRefreshAvailableStreams();

    // The caller owns the widget
    return temp.release();
}

//=============================================================================================================

void LSLAdapter::run()
{
    // producer has access to the RTMSA and publishes the blocks on its own, so there is nothing left to do here.
}

//=============================================================================================================

void LSLAdapter::onRefreshAvailableStreams()
{
    // lsl stream scanning is time-consuming, run in background:
    if (!m_updateStreamsFuture.valid()) {
        m_updateStreamsFuture = mne::ThreadPool::global().submit([pThis = QPointer<LSLAdapter>(this)]() {
            QVector<mne::stream_info> vStreams = scanAvailableLSLStreams();
            if (pThis) {
                QMetaObject::invokeMethod(pThis, &LSLAdapter::onLSLStreamScanReady, Qt::QueuedConnection);
            }
            return vStreams;
        });
    }
}

//=============================================================================================================

void LSLAdapter::onLSLStreamScanReady()
{
    // save result streams
    m_vAvailableStreams = m_updateStreamsFuture.get();

    // check whether any streams are available
    if (m_vAvailableStreams.size() == 0) {
        m_bHasValidStream = false;
        // overwrite current stream with default constructor, this will also result in correct UI display
        m_currentStream = mne::stream_info();
    } else {
        // check whether we had a valid stream, and if its still amongst the available ones
        if (m_bHasValidStream) {
            if (!std::ranges::contains(m_vAvailableStreams, m_currentStream.uid(), &mne::stream_info::uid)) {
                Log::debug("[LSLAdapter] Old stream no longer available, switching to first available stream");
                m_currentStream = m_vAvailableStreams[0];
                m_bHasValidStream = true;
            }
            // else-case: no need to change anything
        } else {
            // simply take first stream
            m_currentStream = m_vAvailableStreams[0];
            m_bHasValidStream = true;
        }
    }

    // tell UI
    emit updatedAvailableLSLStreams(m_vAvailableStreams, m_currentStream);
}

//=============================================================================================================

QVector<mne::stream_info> LSLAdapter::scanAvailableLSLStreams()
{
    // no filtering implemented so far, simply get all streams
    const auto streams = mne::resolve_streams();
    QVector<mne::stream_info> vAvailableStreams;
    vAvailableStreams.reserve(static_cast<int>(streams.size()));
    for (const auto& stream : streams) {
        vAvailableStreams.append(stream);
    }
    // do validity checks for all stream infos
    for (int i = 0; i < vAvailableStreams.size(); ++i) {
        if (isValid(vAvailableStreams[i]) == false) {
            vAvailableStreams.remove(i);
            i--;
            Log::debug("[LSLAdapter::scanAvailableLSLStreams] Found and removed an invalid stream !");
        }
    }
    return vAvailableStreams;
}

//=============================================================================================================

void LSLAdapter::onStreamSelectionChanged(const mne::stream_info& newStream)
{
    // no validity checks are done, since the UI only knows the streams we told it about
    m_bHasValidStream = true;
    m_currentStream = newStream;
}

//=============================================================================================================

void LSLAdapter::prepareFiffInfo(const mne::stream_info& stream)
{
    // parse fiff info from lsl stream info
    QString type = QString::fromStdString(stream.type()).toUpper();
    if (type == "EEG") {
        // copy basic info into intended member fields
        m_iNumberChannels = stream.channel_count();
        m_fSamplingFrequency = static_cast<float>(stream.nominal_srate());

        // clear old fiff info data
        m_pFiffInfo->clear();
        // set number of channels, sampling frequency and high/-lowpass
        m_pFiffInfo->nchan = m_iNumberChannels;
        m_pFiffInfo->sfreq = m_fSamplingFrequency;

        // set up the channel info
        StringList QSLChNames;
        m_pFiffInfo->chs.clear();

        for (int i = 0; i < m_pFiffInfo->nchan; ++i) {
            // create information for each channel
            QString sChType;
            ChannelInfo fChInfo;

            // set channel name
            sChType = QString("EEG ");
            if (i < 10) {
                sChType.append("00");
            }

            if (i >= 10 && i < 100) {
                sChType.append("0");
            }

            fChInfo.ch_name = sChType.append(sChType.number(i)).toStdString();

            // set channel type
            fChInfo.kind = FIFFV_EEG_CH;

            // set logno
            fChInfo.logNo = i;

            // set coord frame
            fChInfo.coord_frame = FIFFV_COORD_HEAD;

            // set unit
            fChInfo.unit = FIFF_UNIT_V;
            fChInfo.unit_mul = 0;

            // set EEG electrode location - Convert from mm to m
            fChInfo.eeg_loc(0, 0) = 0;
            fChInfo.eeg_loc(1, 0) = 0;
            fChInfo.eeg_loc(2, 0) = 0;

            // set EEG electrode direction - Convert from mm to m
            fChInfo.eeg_loc(0, 1) = 0;
            fChInfo.eeg_loc(1, 1) = 0;
            fChInfo.eeg_loc(2, 1) = 0;

            // also write the eeg electrode locations into the meg loc variable (mne_ex_read_raw() matlab function wants this)
            fChInfo.chpos.r0(0) = 0;
            fChInfo.chpos.r0(1) = 0;
            fChInfo.chpos.r0(2) = 0;

            fChInfo.chpos.ex(0) = 1;
            fChInfo.chpos.ex(1) = 0;
            fChInfo.chpos.ex(2) = 0;

            fChInfo.chpos.ey(0) = 0;
            fChInfo.chpos.ey(1) = 1;
            fChInfo.chpos.ey(2) = 0;

            fChInfo.chpos.ez(0) = 0;
            fChInfo.chpos.ez(1) = 0;
            fChInfo.chpos.ez(2) = 1;

            QSLChNames.push_back(sChType.toStdString());

            m_pFiffInfo->chs.push_back(fChInfo);
        }

        // set channel names in fiff_info_base
        m_pFiffInfo->ch_names = QSLChNames;

        // set head projection
        m_pFiffInfo->dev_head_t.from = FIFFV_COORD_DEVICE;
        m_pFiffInfo->dev_head_t.to = FIFFV_COORD_HEAD;
        m_pFiffInfo->ctf_head_t.from = FIFFV_COORD_DEVICE;
        m_pFiffInfo->ctf_head_t.to = FIFFV_COORD_HEAD;
    } else {
        Log::debug("[LSLAdapterProducer::setStreamInfo] Type {} not implemented !", type.toStdString());
        return;
    }
}

//=============================================================================================================

void LSLAdapter::onBlockSizeChanged(const int newBlockSize)
{
    m_iOutputBlockSize = newBlockSize;
}

//=============================================================================================================

QString LSLAdapter::getBuildInfo()
{
    return QString(LSLADAPTERPLUGIN::buildDateTime()) + QString(" - ") + QString(LSLADAPTERPLUGIN::buildHash());
}
