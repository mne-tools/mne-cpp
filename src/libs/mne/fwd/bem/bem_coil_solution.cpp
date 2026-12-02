//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     bem_coil_solution.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March 2017
 * @brief    BEMCoilSolution implementation — storage for the dense @c ncoil × @c np Geselowitz projection that contracts BEM node potentials into MEG coil readings or EEG electrode voltages.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bem_coil_solution.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BEMCoilSolution::BEMCoilSolution()
: ncoil(0)
, np(0)
{
}

//=============================================================================================================

BEMCoilSolution::~BEMCoilSolution()
{
}
