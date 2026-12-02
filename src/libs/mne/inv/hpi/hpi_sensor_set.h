//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     hpi_sensor_set.h
 * @author   Ruben Doerfel <doerfelruben@aol.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    2.0.0
 * @date     November 2021
 * @brief    Compact MEG sensor-geometry container (positions, orientations, integration weights) used by the HPI fitter.
 *
 * @ref mne::HPISensorSet replaces the verbose
 * @ref mne::SensorCoilSet for read-only use by the HPI fit loop: it
 * stores per-channel integration-point positions @c rmag, surface
 * normals @c cosmag, channel transforms @c tra and integration weights
 * @c w in dense Eigen matrices, plus the linear-combination matrix
 * that maps coil integration points back to channels. The
 * @ref mne::HPISensorSetCreator helper builds an @ref mne::HPISensorSet from an
 * @ref mne::SensorCoilSet, picking the requested integration accuracy
 * (high / medium / low) so the HPI cost function can run on a small
 * hot-loop-friendly data structure.
 */

#ifndef INV_HPI_SENSOR_SET_H
#define INV_HPI_SENSOR_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../inv_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class SensorCoil;
class SensorCoilSet;
}

namespace mne
{
class Transform;
class DigPointSet;
class ChannelInfo;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{
enum class CoilAccuracy : int
{
    high = 2,
    medium = 1,
    low = 0
};

/**
 * @brief Stores MEG sensor geometry (positions, orientations, weights, coil count) for a single sensor type
 *
 * @snippet ex_inv_hpi/main.cpp inv_sensor_set_usage
 */
class INVSHARED_EXPORT HPISensorSet
{
public:
    //=========================================================================================================
    /**
     * Default Constructor.
     */
    explicit HPISensorSet() = default;

    //=========================================================================================================
    /**
     * HPISensorSet that yiealds sensor position, orientation and weights for geometric averaging.
     *
     * @param[in] pFwdCoilSet   The SensorCoilSet to extract the data from.
     *
     */
    explicit HPISensorSet(const std::shared_ptr<mne::SensorCoilSet>& pFwdCoilSet);

    inline int np() const;
    inline int ncoils() const;
    inline Eigen::VectorXd ez(int iSensor) const;
    inline Eigen::MatrixXd ez() const;

    inline Eigen::VectorXd r0(int iSensor) const;
    inline Eigen::MatrixXd r0() const;

    inline Eigen::MatrixXd rmag(int iSensor) const;
    inline Eigen::MatrixXd rmag() const;

    inline Eigen::MatrixXd cosmag(int iSensor) const;
    inline Eigen::MatrixXd cosmag() const;

    inline Eigen::MatrixXd tra(int iSensor) const;
    inline Eigen::MatrixXd tra() const;

    inline Eigen::RowVectorXd w(int iSensor) const;
    inline Eigen::RowVectorXd w() const;

    inline bool operator==(const HPISensorSet& b) const;
    inline bool operator!=(const HPISensorSet& b) const;

private:
    //=========================================================================================================
    /**
     * Initialize data from SensorCoilSet to the sensorset format.
     *
     * @param[in] pFwdCoilSet Coil set to convert.
     *
     */
    void initFromFwdCoilSet(const std::shared_ptr<mne::SensorCoilSet>& pFwdCoilSet);

    //=========================================================================================================
    /**
     * Initialize member matrices for specific size.
     * @param[in] iNchan   The number of channels.
     * @param[in] iNp     The number of integration points.
     */
    void initMatrices(int iNchan, int iNp);

    Eigen::MatrixXd m_ez{Eigen::MatrixXd(0, 0)};
    Eigen::MatrixXd m_r0{Eigen::MatrixXd(0, 0)};
    Eigen::MatrixXd m_rmag{Eigen::MatrixXd(0, 0)};
    Eigen::MatrixXd m_cosmag{Eigen::MatrixXd(0, 0)};
    Eigen::MatrixXd m_tra{Eigen::MatrixXd(0, 0)};
    Eigen::RowVectorXd m_w{Eigen::RowVectorXd(0)};
    int m_ncoils{0};
    int m_np{0};
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline int HPISensorSet::np() const
{
    return m_np;
}

inline int HPISensorSet::ncoils() const
{
    return m_ncoils;
}

inline Eigen::VectorXd HPISensorSet::ez(int iSensor) const
{
    return m_ez.row(iSensor);
}

inline Eigen::MatrixXd HPISensorSet::ez() const
{
    return m_ez;
}

inline Eigen::VectorXd HPISensorSet::r0(int iSensor) const
{
    return m_r0.row(iSensor);
}

inline Eigen::MatrixXd HPISensorSet::r0() const
{
    return m_r0;
}

inline Eigen::RowVectorXd HPISensorSet::w(int iSensor) const
{
    return m_w.segment(Eigen::Index(iSensor) * m_np, m_np);
}

inline Eigen::RowVectorXd HPISensorSet::w() const
{
    return m_w;
}

inline Eigen::MatrixXd HPISensorSet::rmag(int iSensor) const
{
    return m_rmag.block(Eigen::Index(iSensor) * m_np, 0, m_np, 3);
}

inline Eigen::MatrixXd HPISensorSet::rmag() const
{
    return m_rmag;
}

inline Eigen::MatrixXd HPISensorSet::cosmag(int iSensor) const
{
    return m_cosmag.block(Eigen::Index(iSensor) * m_np, 0, m_np, 3);
}

inline Eigen::MatrixXd HPISensorSet::cosmag() const
{
    return m_cosmag;
}

inline Eigen::MatrixXd HPISensorSet::tra() const
{
    return m_tra;
}
//=============================================================================================================

inline bool HPISensorSet::operator==(const HPISensorSet& b) const
{
    return (this->ez() == b.ez() &&
            this->r0() == b.r0() &&
            this->rmag() == b.rmag() &&
            this->cosmag() == b.cosmag() &&
            this->tra() == b.tra() &&
            this->w() == b.w() &&
            this->np() == b.np() &&
            this->ncoils() == b.ncoils());
}

//=============================================================================================================

inline bool HPISensorSet::operator!=(const HPISensorSet& b) const
{
    bool equal = this == &b;
    return !(equal);
}

//=============================================================================================================
/**
 * Create a HPISensorSet struct from a channel list with specified accuracy.
 *
 * @brief Builds HPISensorSet objects from Info channel definitions, applying SSP projections and compensation
 *
 * @snippet ex_inv_hpi/main.cpp inv_sensor_set_usage
 */
class INVSHARED_EXPORT HPISensorSetCreator
{
public:
    //=========================================================================================================
    /**
    * Constructs a MEG HPISensorSet object.
    */
    explicit HPISensorSetCreator();

    //=========================================================================================================
    /**
     * Update HPISensorSet from new channel list with new accuracy.
     *
     * @param[in] channelList   The channel list to create the MEG sensor set from.
     * @param[in] accuracy     The accuracy level to use for the sensor set.
     *
     * @return Sensor set built from the MEG coil definitions, or an empty set if channelList is empty or holds a channel without a MEG coil.
     */
    HPISensorSet updateSensorSet(const std::vector<mne::ChannelInfo>& channelList,
                                 const CoilAccuracy& accuracy);

private:
    std::shared_ptr<mne::SensorCoilSet> m_pCoilDefinitions{nullptr}; // the coil definitions as template
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

} // namespace mne

#endif // INV_HPI_SENSOR_SET_H
