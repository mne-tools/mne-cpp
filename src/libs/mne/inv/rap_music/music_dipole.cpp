//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2011-2026 MNE-CPP Authors
 *
 * @file     music_dipole.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March 2011
 * @brief    Template definitions for @ref mne::MUSICDipole<T> (included from the matching header).
 *
 * Provides the explicit ctor / dtor and the @c clean reset method for
 * @ref mne::MUSICDipole<T>. This file is included from
 * @c music_dipole.h rather than compiled standalone so the templates are
 * available to every translation unit that uses them without an
 * explicit instantiation list.
 */

#ifndef DIPOLE_SOURCES //Because this cpp is part of the header -> template
#define DIPOLE_SOURCES

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "music_dipole.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

template<class T>
MUSICDipole<T>::MUSICDipole()
: m_vecPosition(Matrix<T, 3, 1>::Zero(3))
, m_vecDirection(Matrix<T, 3, 1>::Zero(3))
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
} //Namespace

#endif //DIPOLE_SOURCES
