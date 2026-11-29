//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     dig_point.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Implementation of @ref DigPoint: streaming of one FIFF_DIG_POINT record (kind, ident, xyz).
 *
 * Field layout matches @c fiffDigPointRec on disk so the records can be
 * read straight into the @ref DigPoint array of a
 * @ref DigPointSet.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dig_point.h"


//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DigPoint::DigPoint()
: kind(-1)
, ident(-1)
, coord_frame(-1)
{
    for (std::int32_t i = 0; i < 3; ++i)
        r[i] = -1;
}
