//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     realtimecov.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2014
 * @brief    Definition of the RealTimeCov class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "realtimecov.h"

#include <time.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::scan;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RealTimeCov::RealTimeCov(QObject* parent)
: Measurement(QMetaType::fromName("RealTimeCov::SPtr").id(), parent)
, m_pCov(std::make_shared<Covariance>())
, m_pInfo(std::make_shared<Info>())
, m_bInitialized(false)
{
}

//=============================================================================================================

RealTimeCov::~RealTimeCov()
{
}

//=============================================================================================================

std::shared_ptr<Covariance>& RealTimeCov::getValue()
{
    QMutexLocker locker(&m_qMutex);
    return m_pCov;
}

//=============================================================================================================

void RealTimeCov::setInfo(std::shared_ptr<Info> pInfo)
{
    m_pInfo = std::move(pInfo);
}

//=============================================================================================================

std::shared_ptr<Info> RealTimeCov::getInfo()
{
    return m_pInfo;
}

//=============================================================================================================

void RealTimeCov::setValue(const Covariance& v)
{
    m_qMutex.lock();
    //Store
    *m_pCov = v;
    m_bInitialized = true;
    m_qMutex.unlock();

    emit notify();
}
