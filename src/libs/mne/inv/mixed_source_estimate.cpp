//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mixed_source_estimate.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of MixedSourceEstimate, after MNE-Python 1.13 (mne/source_estimate.py).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mixed_source_estimate.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <numeric>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MixedSourceEstimate::MixedSourceEstimate()
: SourceEstimate()
{
    sourceSpaceType = SourceSpaceType::Mixed;
}

//=============================================================================================================

MixedSourceEstimate::MixedSourceEstimate(Eigen::MatrixXd sourceData, std::vector<VertexIndex> sourceVertices, std::vector<int> sizes, float firstTime, float timeStep)
: SourceEstimate(std::move(sourceData), std::move(sourceVertices), firstTime, timeStep)
{
    sourceSpaceType = SourceSpaceType::Mixed;
    spaceSizes = std::move(sizes);
    nVerticesLh = spaceSizes.empty() ? -1 : spaceSizes.front();
}

//=============================================================================================================

SourceEstimate MixedSourceEstimate::spaces(std::size_t first, std::size_t count) const
{
    first = std::min(first, spaceSizes.size());
    count = std::min(count, spaceSizes.size() - first);
    const auto offset = std::accumulate(spaceSizes.begin(), spaceSizes.begin() + static_cast<std::ptrdiff_t>(first), 0);
    const auto n = std::accumulate(spaceSizes.begin() + static_cast<std::ptrdiff_t>(first), spaceSizes.begin() + static_cast<std::ptrdiff_t>(first + count), 0);
    // A vector estimate has three rows per vertex
    const Eigen::Index rowsPerVertex = !vertices.empty() && data.rows() == 3 * std::ssize(vertices) ? 3 : 1;
    SourceEstimate part(data.middleRows(rowsPerVertex * offset, rowsPerVertex * n), std::vector<VertexIndex>(vertices.begin() + offset, vertices.begin() + offset + n), tmin, tstep);
    part.spaceSizes.assign(spaceSizes.begin() + static_cast<std::ptrdiff_t>(first), spaceSizes.begin() + static_cast<std::ptrdiff_t>(first + count));
    part.subject = subject;
    part.method = method;
    part.orientationType = orientationType;
    return part;
}

//=============================================================================================================

SourceEstimate MixedSourceEstimate::surface() const
{
    SourceEstimate part = spaces(0, 2);
    part.sourceSpaceType = SourceSpaceType::Surface;
    part.nVerticesLh = part.spaceSizes.empty() ? -1 : part.spaceSizes.front();
    return part;
}

//=============================================================================================================

VolSourceEstimate MixedSourceEstimate::volume() const
{
    SourceEstimate part = spaces(2, spaceSizes.size());
    VolSourceEstimate vol(part.data, part.vertices, tmin, tstep);
    vol.spaceSizes = std::move(part.spaceSizes);
    vol.subject = subject;
    vol.method = method;
    vol.orientationType = orientationType;
    return vol;
}
