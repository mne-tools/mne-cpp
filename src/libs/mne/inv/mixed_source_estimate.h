//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mixed_source_estimate.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MixedSourceEstimate: a source estimate on a mixed source space (both hemispheres and volumes), as
 *           MNE-Python's MixedSourceEstimate.
 */

#ifndef INV_MIXED_SOURCE_ESTIMATE_H
#define INV_MIXED_SOURCE_ESTIMATE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_estimate.h"
#include "vol_source_estimate.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * A source estimate on a mixed source space: the rows of the left and the right hemisphere, then those of each
 * volume source space, with the number of vertices of each in spaceSizes (at least two: lh and rh). As
 * MNE-Python's MixedSourceEstimate, surface() and volume() split it into its cortical and volume parts.
 *
 * @brief Source estimate on a mixed (surface and volume) source space.
 *
 * @since 3.0.0
 */
class INVSHARED_EXPORT MixedSourceEstimate : public SourceEstimate
{
public:
    MixedSourceEstimate();

    /**
     * @param[in] sourceData       One row per vertex (three per vertex for a vector estimate), one column per sample.
     * @param[in] sourceVertices   The vertices of all source spaces, in order.
     * @param[in] sizes            The number of vertices of each source space (lh, rh, then the volumes).
     * @param[in] firstTime        Time of the first sample in seconds.
     * @param[in] timeStep         Time between samples in seconds.
     */
    MixedSourceEstimate(Eigen::MatrixXd sourceData, std::vector<mne::VertexIndex> sourceVertices, std::vector<int> sizes, float firstTime, float timeStep);

    /** @return The estimate of the two hemispheres, as MNE-Python's MixedSourceEstimate.surface(). */
    SourceEstimate surface() const;

    /** @return The estimate of the volume source spaces, as MNE-Python's MixedSourceEstimate.volume(). */
    VolSourceEstimate volume() const;

private:
    /** @param[in] first   First source space. @param[in] count   Number of source spaces. @return Rows and vertices of those spaces. */
    SourceEstimate spaces(std::size_t first, std::size_t count) const;
};

} // namespace mne

#endif // INV_MIXED_SOURCE_ESTIMATE_H
