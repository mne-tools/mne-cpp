//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hit_regions.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the HitRegions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hit_regions.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

const HitRegion* HitRegions::at(Point point) const
{
    for (auto it = m_regions.rbegin(); it != m_regions.rend(); ++it) {
        if (it->rect.contains(point)) {
            return &*it;
        }
    }
    return nullptr;
}

//=============================================================================================================

const HitRegion* HitRegions::find(const std::string& id) const
{
    const auto it = std::ranges::find(m_regions, id, &HitRegion::id);
    return it == m_regions.end() ? nullptr : &*it;
}

//=============================================================================================================

std::string HitRegions::next_focus(const std::string& current, bool backward) const
{
    std::vector<const HitRegion*> order;
    order.reserve(m_regions.size());
    for (const HitRegion& region : m_regions) {
        if (region.focusable) {
            order.push_back(&region);
        }
    }
    if (order.empty()) {
        return {};
    }
    const auto it = std::ranges::find_if(order, [&current](const HitRegion* r) {
        return r->id == current;
    });
    const auto n = static_cast<int>(order.size());
    int index = 0;
    if (it == order.end()) {
        index = backward ? n - 1 : 0;
    } else {
        const auto at = static_cast<int>(it - order.begin());
        index = ((backward ? at - 1 : at + 1) % n + n) % n;
    }
    return order[static_cast<std::size_t>(index)]->id;
}
