//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bem_tree_item.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Tree-item wrapping a single BEMSurface compartment for the BEM layer stack.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bem_tree_item.h"

namespace mne::viz::qt
{

BEMTreeItem::BEMTreeItem(const QString& text, const mne::BEMSurface& bemSurf)
: AbstractTreeItem(text, BemItem)
, m_bemSurface(bemSurf)
{
    // BEM surfaces are typically generic geometry without specific shader requirements initially,
    // but they might use a specific color or transparency.
}

const mne::BEMSurface& BEMTreeItem::bemSurfaceData() const
{
    return m_bemSurface;
}

} // namespace mne::viz::qt
