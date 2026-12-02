//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     freesurfer_color_table.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     December 2012
 * @brief    Implementation of @ref mne::FreeSurferColorTable: in-memory FreeSurferColorLUT-style colour and structure lookup table.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "freesurfer_color_table.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FreeSurferColorTable::FreeSurferColorTable()
: orig_tab("")
, numEntries(0)
{
}

//=============================================================================================================

void FreeSurferColorTable::clear()
{
    orig_tab = "";
    numEntries = 0;
    struct_names.clear();
    table = MatrixXi();
}
