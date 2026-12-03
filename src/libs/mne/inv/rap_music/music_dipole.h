//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2011-2026 MNE-CPP Authors
 *
 * @file     music_dipole.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March 2011
 * @brief    Templated dipole and dipole-pair value types used by the RAP-MUSIC scanning algorithm.
 *
 * @ref mne::MUSICDipole<T> is a templated representation of a single
 * current dipole (position + orientation, optionally length and
 * frequency) and @ref mne::MUSICDipolePair<T> a pair of correlated
 * dipoles returned by one iteration of the RAP-MUSIC search. The
 * templates are kept separate from the rest of mne_inv so that
 * scanning code can run in @c float, @c double or even integer-index
 * mode without forcing a global precision choice. The member
 * definitions are in this header because the templates have to be
 * visible at the first point of instantiation.
 */

#ifndef INV_MUSIC_DIPOLE_H
#define INV_MUSIC_DIPOLE_H

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <iostream>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================
template<typename T>
class MUSICDipole;

//=============================================================================================================
/**
 * Declares a MUSICDipolePair structure consisting of two correlated dipoles which are the result of the RAP MUSIC
 * searching algorithm.
 *
 * @brief Pair of correlated dipole indices and orientations found by the RAP MUSIC scanning step
 *
 * @snippet ex_inv_beamformer/main.cpp inv_rap_music_usage
 */
template<typename T>
struct MUSICDipolePair
{
    int m_iIdx1;              /**< Index of dipole one. */
    MUSICDipole<T> m_Dipole1; /**< MUSICDipole one. */

    int m_iIdx2;              /**< Index of dipole two. */
    MUSICDipole<T> m_Dipole2; /**< MUSICDipole two. */

    T m_vCorrelation; /**< Correlation of the dipole pair. */
};

//=============================================================================================================
/**
 * DECLARE CLASS Dipoles
 *
 * @brief Stores position, orientation, and correlation of a single current dipole estimated by RAP MUSIC
 *
 * @snippet ex_inv_beamformer/main.cpp inv_rap_music_usage
 */
template<class T>
class MUSICDipole
{
    //typedef Eigen::Matrix<T, 3, 1> Point3D;

public:
    //=========================================================================================================
    /**
     * Default constructor
     */
    MUSICDipole();

    //=========================================================================================================
    /**
     * dtor
     * Do garbage collecting
     */
    virtual ~MUSICDipole();

    inline T& x()
    {
        return m_vecPosition[0];
    }
    inline T& y()
    {
        return m_vecPosition[1];
    }
    inline T& z()
    {
        return m_vecPosition[2];
    }
    inline T x() const
    {
        return m_vecPosition[0];
    }
    inline T y() const
    {
        return m_vecPosition[1];
    }
    inline T z() const
    {
        return m_vecPosition[2];
    }

    inline T& phi_x()
    {
        return m_vecDirection[0];
    }
    inline T& phi_y()
    {
        return m_vecDirection[1];
    }
    inline T& phi_z()
    {
        return m_vecDirection[2];
    }
    inline T phi_x() const
    {
        return m_vecDirection[0];
    }
    inline T phi_y() const
    {
        return m_vecDirection[1];
    }
    inline T phi_z() const
    {
        return m_vecDirection[2];
    }

    //=========================================================================================================
    /**
     * clean
     */
    void clean();

protected:
private:
    Eigen::Matrix<T, 3, 1> m_vecPosition;
    Eigen::Matrix<T, 3, 1> m_vecDirection;

    double m_dLength;
    double m_dFrequency;

    //TGreensFunction* green;
};
} // NAMESPACE

//TypeDefs
typedef mne::MUSICDipole<int> MUSICDipole_INT;
typedef mne::MUSICDipole<float> MUSICDipole_FLOAT;
typedef mne::MUSICDipole<double> MUSICDipole_DOUBLE;

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

namespace mne
{

template<class T>
MUSICDipole<T>::MUSICDipole()
: m_vecPosition(Eigen::Matrix<T, 3, 1>::Zero(3))
, m_vecDirection(Eigen::Matrix<T, 3, 1>::Zero(3))
, m_dLength(1)
, m_dFrequency(0)
{
}

//=============================================================================================================

template<class T>
MUSICDipole<T>::~MUSICDipole()
{
}

//=============================================================================================================

template<class T>
void MUSICDipole<T>::clean()
{
    m_vecPosition.setZero();
    m_vecDirection.setZero();
    m_dLength = 1;
    m_dFrequency = 0;
}

} // namespace mne

#endif // INV_MUSIC_DIPOLE_H
