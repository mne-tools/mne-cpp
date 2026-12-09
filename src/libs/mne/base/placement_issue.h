//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     placement_issue.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    PlacementIssue and placement_issue_tag(): stable codes of the warnings about data placed at a wrong position.
 *
 * A warning that data may end up at the wrong place - a source that is not on the mesh, a cluster without
 * vertices, a missing coordinate transform, positions in mismatched frames - starts with the tag of its issue,
 * e.g. "[placement/source-off-mesh]". The example gallery (scripts/doxy2mdx/run_examples.py) counts the tags and
 * fails an example run on every one the example does not list as expected, with a reason.
 */

#ifndef BASE_PLACEMENT_ISSUE_H
#define BASE_PLACEMENT_ISSUE_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Why data may be placed at a wrong position.
 *
 * @since 3.0.0
 */
enum class PlacementIssue
{
    SourceOffMesh,          /**< A source or node is not on the mesh it is drawn on, so it stays empty. */
    VertexNotInSourceSpace, /**< A vertex is not one of the source space or the label it is looked up in. */
    EmptyCluster,           /**< A label or cluster holds no source, so it is left out. */
    MissingTransform,       /**< A coordinate transform is missing, so positions stay in their own frame. */
    FrameMismatch           /**< Positions or transforms of mismatched coordinate frames are combined or refused. */
};

//=============================================================================================================
/**
 * @param[in] issue   The issue.
 *
 * @return The tag that starts the warning, e.g. "[placement/source-off-mesh]"; the codes are stable.
 *
 * @since 3.0.0
 */
constexpr std::string_view placement_issue_tag(PlacementIssue issue) noexcept
{
    switch (issue) {
        case PlacementIssue::SourceOffMesh:
            return "[placement/source-off-mesh]";
        case PlacementIssue::VertexNotInSourceSpace:
            return "[placement/vertex-not-in-source-space]";
        case PlacementIssue::EmptyCluster:
            return "[placement/empty-cluster]";
        case PlacementIssue::MissingTransform:
            return "[placement/missing-transform]";
        case PlacementIssue::FrameMismatch:
            break;
    }
    return "[placement/frame-mismatch]";
}

} // namespace mne

#endif // BASE_PLACEMENT_ISSUE_H
