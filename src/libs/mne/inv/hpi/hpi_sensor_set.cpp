//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     hpi_sensor_set.cpp
 * @author   Ruben Doerfel <doerfelruben@aol.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    2.0.0
 * @date     November 2021
 * @brief    Implementation of @ref mne::HPISensorSet and the @c SensorCoilSet → @c HPISensorSet builder.
 *
 * Implements the @c SensorCoilSet → @c HPISensorSet conversion (sizing
 * the per-integration-point matrices, copying positions / normals /
 * weights and the channel transform), the per-channel accessors and
 * the equality operators that drive the cache logic in
 * @ref HPIDataUpdater.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hpi_sensor_set.h"

#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/core/channel_info.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>
#include <iostream>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

HPISensorSet::HPISensorSet(const std::shared_ptr<SensorCoilSet>& pFwdSensorSet)
{
    if (pFwdSensorSet != nullptr) {
        initFromFwdCoilSet(pFwdSensorSet);
    }
}

//=============================================================================================================

void HPISensorSet::initFromFwdCoilSet(const std::shared_ptr<mne::SensorCoilSet>& pFwdSensorSet)
{
    m_ncoils = pFwdSensorSet->ncoil();
    m_np = pFwdSensorSet->coils[0]->np;
    initMatrices(m_ncoils, m_np);

    // get data froms Fwd Coilset
    for (int i = 0; i < m_ncoils; i++) {
        const SensorCoil* coil = pFwdSensorSet->coils[i].get();
        MatrixXd matRmag = MatrixXd::Zero(m_np, 3);
        MatrixXd matCosmag = MatrixXd::Zero(m_np, 3);
        RowVectorXd vecW(m_np);

        m_r0(i, 0) = coil->r0[0];
        m_r0(i, 1) = coil->r0[1];
        m_r0(i, 2) = coil->r0[2];

        m_ez(i, 0) = coil->ez[0];
        m_ez(i, 1) = coil->ez[1];
        m_ez(i, 2) = coil->ez[2];

        const Eigen::Index first = static_cast<Eigen::Index>(i) * m_np;
        for (int p = 0; p < m_np; p++) {
            m_w(first + p) = coil->w[p];
            for (int c = 0; c < 3; c++) {
                matRmag(p, c) = coil->rmag(p, c);
                matCosmag(p, c) = coil->cosmag(p, c);
            }
        }

        m_cosmag.block(first, 0, m_np, 3) = matCosmag;
        m_rmag.block(first, 0, m_np, 3) = matRmag;
    }
    m_tra = MatrixXd::Identity(m_ncoils, m_ncoils);
}

//=============================================================================================================

void HPISensorSet::initMatrices(int ncoils, int np)
{
    m_ez = MatrixXd(ncoils, 3);
    m_r0 = MatrixXd(ncoils, 3);
    m_rmag = MatrixXd(ncoils * np, 3);
    m_cosmag = MatrixXd(ncoils * np, 3);
    m_cosmag = MatrixXd(ncoils * np, 3);
    m_tra = MatrixXd(ncoils, ncoils);
    m_w = RowVectorXd(ncoils * np);
}

//=============================================================================================================

HPISensorSetCreator::HPISensorSetCreator()
{
    m_pCoilDefinitions = SensorCoilSet::read_coil_defs(mne::resource_path("general/coilDefinitions/coil_def.dat"));
}

//=============================================================================================================

HPISensorSet HPISensorSetCreator::updateSensorSet(const std::vector<mne::ChannelInfo>& channelList,
                                                  const CoilAccuracy& accuracy)
{
    if (channelList.empty()) {
        return HPISensorSet();
    } else {
        auto pCoilMeg = std::shared_ptr<SensorCoilSet>(m_pCoilDefinitions->create_meg_coils(channelList, static_cast<int>(channelList.size()), static_cast<int>(accuracy)).release());
        return HPISensorSet(pCoilMeg);
    }
}

//=============================================================================================================
