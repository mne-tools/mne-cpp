//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_edit.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Copies a FIFF file without chosen tags or blocks, so a test can feed a reader a file that lacks them.
 *
 * @code
 * // The source space of the copy has no vertex normals
 * QVERIFY(copyFiffWithout(valid, broken, [](int block, int kind) {
 *     return block == FIFFB_MNE_SOURCE_SPACE && kind == FIFF_MNE_SOURCE_SPACE_NORMALS;
 * }));
 * @endcode
 */

#ifndef MNE_TESTFRAMES_FIFF_EDIT_H
#define MNE_TESTFRAMES_FIFF_EDIT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>

//=============================================================================================================
/**
 * Removes the tags and blocks a test wants to drop from a parsed directory tree.
 *
 * @param[in, out] node        The block whose entries and children are pruned.
 * @param[in] dropTag          True for the tags (block type, tag kind) to leave out.
 * @param[in] dropBlock        True for the block types to leave out; may be empty.
 *
 * @since 3.0.0
 */
inline void pruneFiffNode(mne::FIFFDirNode& node,
                          const std::function<bool(int, int)>& dropTag,
                          const std::function<bool(int)>& dropBlock)
{
    std::erase_if(node.dir, [&](const mne::FIFFDirEntry& entry) { return dropTag && dropTag(node.type, entry.kind); });
    std::erase_if(node.children, [&](const std::shared_ptr<mne::FIFFDirNode>& child) { return dropBlock && dropBlock(child->type); });
    for (const std::shared_ptr<mne::FIFFDirNode>& child : node.children) {
        pruneFiffNode(*child, dropTag, dropBlock);
    }
}

//=============================================================================================================
/**
 * Copies a FIFF file block by block and leaves out the chosen tags and blocks.
 *
 * @param[in] source       The file to copy.
 * @param[in] target       The copy.
 * @param[in] dropTag      True for the tags (block type, tag kind) to leave out; may be empty.
 * @param[in] dropBlock    True for the block types to leave out with their contents; may be empty.
 *
 * @return Whether the copy was written.
 *
 * @since 3.0.0
 */
inline bool copyFiffWithout(const std::filesystem::path& source,
                            const std::filesystem::path& target,
                            const std::function<bool(int, int)>& dropTag,
                            const std::function<bool(int)>& dropBlock = {})
{
    auto in = mne::FIFFStream::open(source);
    if (!in) {
        return false;
    }
    const std::shared_ptr<mne::FIFFDirNode>& root = in->dirtree();
    pruneFiffNode(*root, dropTag, dropBlock);
    auto out = mne::FIFFStream::start_file(target);
    if (!out) {
        return false;
    }
    for (const std::shared_ptr<mne::FIFFDirNode>& child : root->children) {
        if (!mne::FIFFDirNode::copy_tree(*in, in->id(), std::span(&child, 1), *out)) {
            return false;
        }
    }
    out->end_file();
    return true;
}

#endif // MNE_TESTFRAMES_FIFF_EDIT_H
