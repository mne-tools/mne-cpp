//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fwd_msh_light_set.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Collection of @ref mne::FwdMshLight sources making up the viewer lighting rig.
 *
 * @ref mne::FwdMshLightSet aggregates the lights (typically a key /
 * fill / rim trio) and is consumed by @ref mne::FwdMshDisplaySurfaceSet when
 * saving or restoring a viewer scene.
 */

#ifndef FWD_MSH_LIGHT_SET_H
#define FWD_MSH_LIGHT_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"
#include "fwd_msh_light.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Collection of lights defining the lighting setup for 3-D rendering.
 */
class FWDSHARED_EXPORT FwdMshLightSet
{
public:
    //=========================================================================================================
    /**
     * Constructs an empty FwdMshLightSet.
     */
    FwdMshLightSet() = default;

    FwdMshLightSet(const FwdMshLightSet& other)
    : name(other.name)
    {
        lights.reserve(other.lights.size());
        for (const auto& l : other.lights)
            lights.push_back(std::make_unique<FwdMshLight>(*l));
    }

    FwdMshLightSet& operator=(const FwdMshLightSet& other)
    {
        if (this != &other) {
            name = other.name;
            lights.clear();
            lights.reserve(other.lights.size());
            for (const auto& l : other.lights)
                lights.push_back(std::make_unique<FwdMshLight>(*l));
        }
        return *this;
    }

    FwdMshLightSet(FwdMshLightSet&&) = default;
    FwdMshLightSet& operator=(FwdMshLightSet&&) = default;

    //=========================================================================================================
    /**
     * Destructor.
     */
    ~FwdMshLightSet() = default;

public:
    std::string name;                                 /**< Name of this light set. */
    std::vector<std::unique_ptr<FwdMshLight>> lights; /**< Owned light objects. */

    /**
     * @brief Returns the number of lights in the set.
     *
     * @return Number of owned light objects.
     */
    int nlight() const
    {
        return static_cast<int>(lights.size());
    }
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // FWD_MSH_LIGHT_SET_H
