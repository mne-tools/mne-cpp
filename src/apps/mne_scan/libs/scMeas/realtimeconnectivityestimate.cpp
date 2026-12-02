//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     realtimeconnectivityestimate.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     October, 2016
 * @brief    Definition of the RealTimeConnectivityEstimate class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "realtimeconnectivityestimate.h"

#include <mne/connectivity/network/connectivity_network.h>
#include <mne/fwd/fwd_solution.h>
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::scan;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RealTimeConnectivityEstimate::RealTimeConnectivityEstimate(QObject* parent)
: Measurement(QMetaType::fromName("RealTimeConnectivityEstimate::SPtr").id(), parent)
, m_pAnnotSet(std::make_shared<FreeSurferAnnotationSet>())
, m_pSurfSet(std::make_shared<FreeSurferSurfaceSet>())
, m_pFwdSolution(std::make_shared<FwdSolution>())
, m_pNetwork(QSharedPointer<ConnectivityNetwork>::create())
, m_bInitialized(false)
{
}

//=============================================================================================================

RealTimeConnectivityEstimate::~RealTimeConnectivityEstimate()
{
}

//=============================================================================================================

QSharedPointer<ConnectivityNetwork>& RealTimeConnectivityEstimate::getValue()
{
    QMutexLocker locker(&m_qMutex);
    return m_pNetwork;
}

//=============================================================================================================

void RealTimeConnectivityEstimate::setValue(const ConnectivityNetwork& v)
{
    m_qMutex.lock();

    //Store
    *m_pNetwork = v;

    m_bInitialized = true;

    m_qMutex.unlock();

    emit notify();
}
