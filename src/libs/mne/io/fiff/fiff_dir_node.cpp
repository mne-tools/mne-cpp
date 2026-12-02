//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_dir_node.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Eric Larson <larson.eric.d@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Florian Schlembach <fschlembach@web.de>
 * @since    0.1.0
 * @date     July 2012
 * @brief    Implementation of @ref FIFFDirNode: builds the FIFFB_* block tree from the parsed directory and walks it for typed lookups.
 *
 * @ref FIFFDirNode::make_dir_tree assembles the tree once after the
 * directory tag is parsed; @ref dir_tree_find drives every higher-level
 * reader (@ref Info, @ref Raw, @ref Evoked,
 * @ref Covariance, ...) to its block of interest.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_dir_node.h"

#include "fiff_stream.h"
#include "fiff_tag.h"
#include "fiff_explain.h"
#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <cstdint>

//#include <mne/core/compensation.h>
//#include <mne/core/projection.h>
//#include <mne/core/info.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FIFFDirNode::FIFFDirNode()
: type(-1)
{
}

//=============================================================================================================

//=============================================================================================================

FIFFDirNode::~FIFFDirNode()
{
}

//=============================================================================================================

bool FIFFDirNode::copy_tree(FIFFStream& source, const FIFFId& in_id, std::span<const std::shared_ptr<FIFFDirNode>> p_Nodes, FIFFStream& target)
{
    if (p_Nodes.size() <= 0)
        return false;

    std::int32_t k, p;

    for (k = 0; k < std::ssize(p_Nodes); ++k) {
        target.start_block(p_Nodes[k]->type); //8
        if (p_Nodes[k]->id.version != -1) {
            if (in_id.version != -1)
                target.write_id(FIFF_PARENT_FILE_ID, in_id); //9

            target.write_id(FIFF_BLOCK_ID);                        //10
            target.write_id(FIFF_PARENT_BLOCK_ID, p_Nodes[k]->id); //11
        }
        for (p = 0; p < p_Nodes[k]->nent(); ++p) {
            //
            //   Do not copy these tags
            //
            if (p_Nodes[k]->dir[p].kind == FIFF_BLOCK_ID || p_Nodes[k]->dir[p].kind == FIFF_PARENT_BLOCK_ID || p_Nodes[k]->dir[p].kind == FIFF_PARENT_FILE_ID)
                continue;

            // Copy the tag verbatim; read_tag and write_tag reproduce its bytes
            source.set_little_endian(false);
            std::optional<FIFFTag> tag;
            if (tag = source.read_tag(p_Nodes[k]->dir[p].pos); !tag)
                return false;
            tag->next = FIFFV_NEXT_SEQ;
            target.set_little_endian(false);
            target.write_tag(*tag);
        }
        for (p = 0; p < p_Nodes[k]->nchild(); ++p) {
            FIFFDirNode::copy_tree(source, in_id, std::span(&p_Nodes[k]->children[p], 1), target);
        }
        target.end_block(p_Nodes[k]->type);
    }
    return true;
}

//=============================================================================================================

std::vector<std::shared_ptr<FIFFDirNode>> FIFFDirNode::dir_tree_find(fiff_int_t p_kind)
{
    std::vector<std::shared_ptr<FIFFDirNode>> found;
    collect(p_kind, found);
    return found;
}

//=============================================================================================================

void FIFFDirNode::collect(fiff_int_t kind, std::vector<std::shared_ptr<FIFFDirNode>>& found)
{
    if (type == kind) {
        found.push_back(shared_from_this());
    }
    for (const std::shared_ptr<FIFFDirNode>& child : children) {
        child->collect(kind, found);
    }
}

//=============================================================================================================

std::optional<FIFFTag> FIFFDirNode::find_tag(FIFFStream& stream, fiff_int_t findkind) const
{
    const auto entry = std::ranges::find(dir, findkind, &FIFFDirEntry::kind);
    return entry != dir.end() ? stream.read_tag(entry->pos) : std::nullopt;
}

//=============================================================================================================

bool FIFFDirNode::has_tag(fiff_int_t findkind)
{
    for (std::int32_t p = 0; p < this->nent(); ++p)
        if (this->dir.at(p).kind == findkind)
            return true;
    return false;
}

//=============================================================================================================

bool FIFFDirNode::has_kind(fiff_int_t p_kind) const
{
    if (this->type == p_kind)
        return true;

    std::vector<std::shared_ptr<FIFFDirNode>>::const_iterator i;
    for (i = this->children.begin(); i != this->children.end(); ++i)
        if ((*i)->has_kind(p_kind))
            return true;

    return false;
}

//=============================================================================================================

// MNE-C fiff_explain / fiff_explain_block: names padded to a fixed column
static std::string explained(int kind, const std::string& name, int width)
{
    return name.empty() ? std::format("Cannot explain: {}", kind) : std::format("{} = {:<{}}", kind, name, width);
}

//=============================================================================================================

void FIFFDirNode::print(std::ostream& out, int indent) const
{
    const std::string pad(static_cast<std::size_t>(std::max(indent, 0)), ' ');
    out << pad << explained(type, FIFFExplain::block(type), 14) << " { ";
    if (!id.empty()) {
        out << std::format("\t{}.{} 0x{:x}{:x} {} {} ", id.version >> 16, id.version & 0xFFFF, static_cast<unsigned>(id.machid[0]), static_cast<unsigned>(id.machid[1]), id.time.secs, id.time.usecs);
    }
    out << '\n';

    for (int j = 0; j < nent();) {
        const int kind = dir[j].kind;
        int count = 1;
        while (j + count < nent() && dir[j + count].kind == kind) {
            ++count;
        }
        out << pad << "  " << explained(kind, FIFFExplain::tag(kind), 15);
        if (count > 1) {
            out << " [" << count << ']';
        }
        out << '\n';
        j += count;
    }
    for (const std::shared_ptr<FIFFDirNode>& child : children) {
        child->print(out, indent + 5);
    }
    out << pad << "}\n";
}

//=============================================================================================================

fiff_int_t FIFFDirNode::nent() const
{
    return static_cast<fiff_int_t>(dir.size());
}

//=============================================================================================================

fiff_int_t FIFFDirNode::nchild() const
{
    return static_cast<fiff_int_t>(children.size());
}
