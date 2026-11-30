//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inv_named_vector.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Named one-dimensional counterpart of @ref mne::FwdNamedMatrix.
 *
 * Stores a vector whose entries are tagged with a @c StringList of
 * labels, used for example for SSP weights or for one-sensor mappings.
 * Provides the same name-indexed access as the matrix flavour so callers
 * can robustly select sensors irrespective of their position in the
 * FIFF channel list.
 */

#ifndef INV_NAMED_VECTOR_H
#define INV_NAMED_VECTOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/**
 * Named vector - vector specification with a channel list.
 */
class INVSHARED_EXPORT InvNamedVector
{
public:
    InvNamedVector() = default;
    ~InvNamedVector() = default;

    //=========================================================================================================
    /**
     * Pick elements from this named vector by name matching, writing them
     * into a result vector ordered according to the supplied name list.
     *
     * @param[in]  pick_names   Names to pick; a name that is not present picks zero.
     * @param[in]  require_all  If true, fail when any name is not found.
     * @param[out] res          One value per name in @p pick_names.
     *
     * @return false if this vector has no names, @p res has the wrong size, or a required name is missing.
     */
    [[nodiscard]] bool pick(std::span<const std::string> pick_names, bool require_all, Eigen::Ref<Eigen::VectorXf> res) const;

    StringList names;     /**< Name list for the elements. */
    Eigen::VectorXf data; /**< The data itself. */
};

} // namespace mne

#endif // INV_NAMED_VECTOR_H
