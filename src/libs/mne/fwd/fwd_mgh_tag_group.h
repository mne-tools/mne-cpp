//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_mgh_tag_group.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Ordered group of @ref mne::FwdMghTag entries appended to an MGH/MGZ file.
 *
 * @ref mne::FwdMghTagGroup gathers every tag present at the tail of
 * an MGH volume and offers typed accessors for the commonly used kinds
 * (@c MGH_TAG_OLD_COLORTABLE, @c MGH_TAG_MGH_XFORM,
 * @c MGH_TAG_CMDLINE, ...) so callers do not have to walk the raw byte
 * stream.
 */

#ifndef FWD_MGH_TAG_GROUP_H
#define FWD_MGH_TAG_GROUP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"
#include "fwd_mgh_tag.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Collection of FwdMghTag entries from a FreeSurfer MGH/MGZ file footer.
 *
 * Holds its tags by value.
 */
class FWDSHARED_EXPORT FwdMghTagGroup
{
public:
    //=========================================================================================================
    /**
     * Constructs an empty FwdMghTagGroup.
     */
    FwdMghTagGroup() = default;

public:
    std::vector<FwdMghTag> tags; /**< The tags in file order. */

    /**
     * @brief Returns the number of tags in the group.
     *
     * @return Number of owned tag entries.
     */
    int ntags() const
    {
        return static_cast<int>(tags.size());
    }
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne

#endif // FWD_MGH_TAG_GROUP_H
