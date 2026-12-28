//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_storage.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The raw data of HDF5 datasets (HDF5 File Format Specification 3.0, IV.A.2.i, IV.A.2.l, VII): compact,
 *           contiguous and chunked layouts, the chunk indexes (version 1 B-tree, single chunk, implicit, fixed array,
 *           extensible array, version 2 B-tree) and the deflate, shuffle, Fletcher-32 and scale-offset filters.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_format_p.h"

#include <mne/base/byte_stream.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <format>
#include <span>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::hdf5_detail;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::unexpected<Error> damaged(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("HDF5: damaged {}", what)));
}

std::unexpected<Error> unsupported(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Unsupported, std::format("HDF5: {} is not supported", what)));
}

/**
 * Decodes a chunk of HDF5's scale-offset filter (H5Zscaleoffset.c of HDF5 2.0): a header (the minimum number of
 * bits per value, the size and the bytes of the minimum), then the values minus the minimum in that many bits,
 * most significant bit first. Integers are offset by the minimum; floating-point values (D-scaling) are
 * value / 10^D + minimum in their own precision; the largest code is the fill value when the dataset has one.
 * HDF5 keeps the values in the memory byte order of the machine that wrote them, taken as little-endian.
 *
 * @param[in] in   The stored chunk.
 * @param[in] cd   The client data of the filter (20 values).
 * @param[in] chunkBytes   The bytes of a chunk, which the elements may not exceed.
 *
 * @return The elements in the byte order of the dataset.
 */
Expected<std::vector<std::byte>> scale_offset_decode(std::span<const std::byte> in, std::span<const std::uint32_t> cd, std::uint64_t chunkBytes)
{
    constexpr std::size_t kHeader = 21;
    if (cd.size() != 20) {
        return damaged("scale-offset parameters");
    }
    const std::uint32_t scaleType = cd[0];
    const auto scaleFactor = static_cast<std::int32_t>(cd[1]);
    const std::uint64_t count = cd[2];
    const bool isFloat = cd[3] == 1;
    const std::uint32_t size = cd[4];
    const bool bigEndian = cd[6] == 1;
    const bool fillDefined = cd[7] == 1;
    if (cd[3] > 1 || (size != 1 && size != 2 && size != 4 && size != 8) || (isFloat && size < 4)) {
        return unsupported(std::format("scale-offset of class {} and size {}", cd[3], size));
    }
    if (isFloat && scaleType != 0) {
        return unsupported("scale-offset with E-scaling");
    }
    if (!isFloat && scaleFactor >= 0 && static_cast<std::uint32_t>(scaleFactor) == 8 * size) {
        return std::vector<std::byte>(in.begin(), in.end());
    }
    if (in.size() < 5) {
        return damaged("scale-offset chunk");
    }
    std::uint32_t minbits = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        minbits |= std::uint32_t{std::to_integer<std::uint8_t>(in[i])} << (8 * i);
    }
    const std::size_t minvalSize = std::min<std::size_t>(8, std::to_integer<std::uint8_t>(in[4]));
    if (minbits > 8 * size || in.size() < 5 + minvalSize) {
        return damaged("scale-offset chunk header");
    }
    std::uint64_t minval = 0;
    for (std::size_t i = 0; i < minvalSize; ++i) {
        minval |= std::uint64_t{std::to_integer<std::uint8_t>(in[5 + i])} << (8 * i);
    }
    const std::uint64_t outBytes = count * size;
    if (outBytes > chunkBytes) {
        return damaged("scale-offset parameters (more elements than the chunk)");
    }
    if (minbits == 8 * size) {
        if (in.size() < kHeader + outBytes) {
            return damaged("scale-offset chunk");
        }
        // Stored as the writer held them in memory (little-endian), so swapped for a big-endian dataset as HDF5 does
        std::vector<std::byte> raw(in.begin() + kHeader, in.begin() + static_cast<std::ptrdiff_t>(kHeader + outBytes));
        if (bigEndian) {
            for (std::uint64_t i = 0; i < count; ++i) {
                std::reverse(raw.begin() + static_cast<std::ptrdiff_t>(i * size), raw.begin() + static_cast<std::ptrdiff_t>((i + 1) * size));
            }
        }
        return raw;
    }
    if (count != 0 && (in.size() - std::min<std::size_t>(in.size(), kHeader)) * 8 / count < minbits) {
        return damaged("scale-offset chunk (too few bits)");
    }
    // The fill value, stored little-endian in four-byte pieces from cd[8]
    std::uint64_t fill = 0;
    for (std::uint32_t b = 0; b < size; ++b) {
        fill |= std::uint64_t{(cd[8 + b / 4] >> (8 * (b % 4))) & 0xFFu} << (8 * b);
    }
    const std::uint64_t mask = (std::uint64_t{1} << minbits) - 1;
    const std::uint64_t width = size == 8 ? ~std::uint64_t{0} : (std::uint64_t{1} << (8 * size)) - 1;
    std::vector<std::byte> out(outBytes);
    std::size_t bit = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        std::uint64_t code = 0;
        for (std::uint32_t k = 0; k < minbits; ++k, ++bit) {
            code = (code << 1) | ((std::to_integer<std::uint8_t>(in[kHeader + bit / 8]) >> (7 - bit % 8)) & 1u);
        }
        std::uint64_t value = 0;
        if (fillDefined && code == mask) {
            value = fill;
        } else if (!isFloat) {
            value = (code + minval) & width;
        } else if (size == 4) {
            const float minimum = std::bit_cast<float>(static_cast<std::uint32_t>(minval));
            value = std::bit_cast<std::uint32_t>(static_cast<float>(static_cast<std::int32_t>(code)) / std::pow(10.0f, static_cast<float>(scaleFactor)) + minimum);
        } else {
            const double minimum = std::bit_cast<double>(minval);
            value = std::bit_cast<std::uint64_t>(static_cast<double>(static_cast<std::int64_t>(code)) / std::pow(10.0, static_cast<double>(scaleFactor)) + minimum);
        }
        for (std::uint32_t b = 0; b < size; ++b) {
            out[i * size + (bigEndian ? size - 1 - b : b)] = static_cast<std::byte>((value >> (8 * b)) & 0xFFu);
        }
    }
    return out;
}

/** Fletcher-32 of HDF5 (H5_checksum_fletcher32): sums of the 16-bit big-endian words. */
std::uint32_t fletcher32(std::span<const std::byte> data)
{
    std::uint32_t sum1 = 0;
    std::uint32_t sum2 = 0;
    std::size_t words = data.size() / 2;
    std::size_t at = 0;
    while (words > 0) {
        std::size_t block = std::min<std::size_t>(words, 360);
        words -= block;
        while (block-- > 0) {
            sum1 += (std::uint32_t{std::to_integer<std::uint8_t>(data[at])} << 8) | std::to_integer<std::uint8_t>(data[at + 1]);
            at += 2;
            sum2 += sum1;
        }
        sum1 = (sum1 & 0xFFFFu) + (sum1 >> 16);
        sum2 = (sum2 & 0xFFFFu) + (sum2 >> 16);
    }
    if (data.size() % 2 != 0) {
        sum1 += std::uint32_t{std::to_integer<std::uint8_t>(data[at])} << 8;
        sum2 += sum1;
        sum1 = (sum1 & 0xFFFFu) + (sum1 >> 16);
        sum2 = (sum2 & 0xFFFFu) + (sum2 >> 16);
    }
    sum1 = (sum1 & 0xFFFFu) + (sum1 >> 16);
    sum2 = (sum2 & 0xFFFFu) + (sum2 >> 16);
    return (sum2 << 16) | sum1;
}

/** Element offsets of the chunk with linear index @p index in a grid of @p counts chunks of @p chunk elements. */
std::vector<std::uint64_t> chunk_origin(std::uint64_t index, const std::vector<std::uint64_t>& counts, const std::vector<std::uint64_t>& chunk)
{
    std::vector<std::uint64_t> origin(counts.size(), 0);
    for (std::size_t d = counts.size(); d-- > 0;) {
        const std::uint64_t n = std::max<std::uint64_t>(counts[d], 1);
        origin[d] = (index % n) * chunk[d];
        index /= n;
    }
    return origin;
}

bool bit_set(std::span<const std::byte> bitmap, std::uint64_t bit)
{
    // Most significant bit first, as H5VM_bit_get
    return bit / 8 < bitmap.size() && (std::to_integer<std::uint8_t>(bitmap[static_cast<std::size_t>(bit / 8)]) & (0x80u >> (bit % 8))) != 0;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5FileData
//=============================================================================================================

Expected<StorageLayout> HDF5FileData::layoutOf(const HDF5ObjectData& holder)
{
    const Message* m = holder.find(kLayout);
    if (m == nullptr) {
        return damaged("dataset without a layout message");
    }
    Cursor c(m->data, offsetSize, lengthSize);
    StorageLayout layout;
    layout.version = c.u8();
    if (layout.version == 1 || layout.version == 2) {
        const std::uint8_t rank = c.u8();
        const std::uint8_t layoutClass = c.u8();
        c.skip(5);
        if (rank == 0 || rank > kMaxRank + 1 || layoutClass > 2) {
            return damaged("layout message");
        }
        if (layoutClass != 0) {
            layout.address = c.offset();
        }
        std::vector<std::uint64_t> dims;
        for (std::uint8_t k = 0; k < rank; ++k) {
            dims.push_back(c.u32());
        }
        if (layoutClass == 2) {
            layout.layoutClass = HDF5Layout::Chunked;
            layout.index = HDF5ChunkIndex::BTreeV1;
            c.u32(); // element size
            layout.chunk = dims;
        } else if (layoutClass == 1) {
            layout.layoutClass = HDF5Layout::Contiguous;
            layout.chunk = dims; // the dataset dimensions; the size follows from the dataspace
            layout.size = ~std::uint64_t{0};
        } else {
            layout.layoutClass = HDF5Layout::Compact;
            const std::uint32_t size = c.u32();
            const std::span<const std::byte> data = c.bytes(size);
            layout.compact.assign(data.begin(), data.end());
        }
    } else if (layout.version >= 3 && layout.version <= 5) {
        // Version 5 (HDF5 2.0, written for filtered chunks) is encoded as version 4
        const std::uint8_t layoutClass = c.u8();
        if (layoutClass == 0) {
            layout.layoutClass = HDF5Layout::Compact;
            const std::uint16_t size = c.u16();
            const std::span<const std::byte> data = c.bytes(size);
            layout.compact.assign(data.begin(), data.end());
        } else if (layoutClass == 1) {
            layout.layoutClass = HDF5Layout::Contiguous;
            layout.address = c.offset();
            layout.size = c.length();
        } else if (layoutClass == 2 && layout.version == 3) {
            layout.layoutClass = HDF5Layout::Chunked;
            layout.index = HDF5ChunkIndex::BTreeV1;
            const std::uint8_t rank = c.u8();
            if (rank == 0 || rank > kMaxRank + 1) {
                return damaged("layout message (chunk rank)");
            }
            layout.address = c.offset();
            // The last dimension is the element size
            for (std::uint8_t k = 0; k < rank; ++k) {
                layout.chunk.push_back(c.u32());
            }
        } else if (layoutClass == 2) {
            layout.layoutClass = HDF5Layout::Chunked;
            layout.flags = c.u8();
            const std::uint8_t rank = c.u8();
            const std::uint8_t encoded = c.u8();
            if (rank == 0 || rank > kMaxRank + 1 || encoded == 0 || encoded > 8) {
                return damaged("layout message (chunk dimensions)");
            }
            for (std::uint8_t k = 0; k < rank; ++k) {
                layout.chunk.push_back(c.unsignedOf(encoded));
            }
            const std::uint8_t indexType = c.u8();
            switch (indexType) {
                case 1:
                    layout.index = HDF5ChunkIndex::SingleChunk;
                    if ((layout.flags & 0x2u) != 0) {
                        layout.singleFilteredSize = c.length();
                        layout.singleFilterMask = c.u32();
                    }
                    break;
                case 2:
                    layout.index = HDF5ChunkIndex::Implicit;
                    break;
                case 3:
                    layout.index = HDF5ChunkIndex::FixedArray;
                    layout.indexParams[0] = c.u8();
                    break;
                case 4:
                    layout.index = HDF5ChunkIndex::ExtensibleArray;
                    for (std::size_t k = 0; k < 5; ++k) {
                        layout.indexParams[k] = c.u8();
                    }
                    break;
                case 5:
                    layout.index = HDF5ChunkIndex::BTreeV2;
                    c.skip(6);
                    break;
                default:
                    return damaged(std::format("layout message (chunk index type {})", indexType));
            }
            layout.address = c.offset();
        } else if (layoutClass == 3) {
            layout.layoutClass = HDF5Layout::Virtual;
        } else {
            return damaged("layout message (class)");
        }
    } else {
        return damaged(std::format("layout message (version {})", layout.version));
    }
    if (!c.ok()) {
        return damaged("layout message");
    }
    if (layout.layoutClass == HDF5Layout::Chunked) {
        // The last chunk dimension is the element size
        layout.chunk.pop_back();
        if (layout.chunk.empty() || std::any_of(layout.chunk.begin(), layout.chunk.end(), [](std::uint64_t d) { return d == 0; })) {
            return damaged("layout message (chunk of size 0)");
        }
    }
    return layout;
}

//=============================================================================================================

Expected<std::vector<Filter>> HDF5FileData::filtersOf(const HDF5ObjectData& holder)
{
    std::vector<Filter> out;
    const Message* m = holder.find(kFilterPipeline);
    if (m == nullptr) {
        return out;
    }
    Cursor c(m->data, offsetSize, lengthSize);
    const std::uint8_t version = c.u8();
    const std::uint8_t count = c.u8();
    if (version == 1) {
        c.skip(6);
    } else if (version != 2) {
        return damaged("filter pipeline message");
    }
    for (std::uint8_t i = 0; i < count && c.ok(); ++i) {
        Filter f;
        f.id = c.u16();
        const std::uint16_t nameLength = version == 1 || f.id >= 256 ? c.u16() : 0;
        f.flags = c.u16();
        const std::uint16_t values = c.u16();
        c.skip(version == 1 ? (nameLength + 7u) / 8u * 8u : nameLength);
        for (std::uint16_t k = 0; k < values; ++k) {
            f.clientData.push_back(c.u32());
        }
        if (version == 1 && values % 2 != 0) {
            c.skip(4);
        }
        out.push_back(std::move(f));
    }
    if (!c.ok()) {
        return damaged("filter pipeline message");
    }
    return out;
}

//=============================================================================================================

Expected<std::vector<Chunk>> HDF5FileData::chunks(const StorageLayout& layout, const HDF5Dataspace& space, std::size_t elementSize, bool filtered)
{
    const std::vector<std::uint64_t>& dims = space.dims();
    const std::size_t rank = dims.size();
    std::vector<Chunk> out;
    if (layout.chunk.size() != rank || rank == 0) {
        return damaged("layout message (chunk rank differs from the dataspace)");
    }
    const auto chunkElements = checked_product(layout.chunk);
    if (!chunkElements || *chunkElements > kMaxElementBytes / std::max<std::size_t>(elementSize, 1)) {
        return damaged("layout message (chunk too large)");
    }
    const std::uint64_t chunkBytes = *chunkElements * elementSize;
    // Chunks per dimension over the current and over the maximum dimensions (unlimited: the current ones)
    std::vector<std::uint64_t> counts(rank);
    std::vector<std::uint64_t> maxCounts(rank);
    for (std::size_t d = 0; d < rank; ++d) {
        counts[d] = (dims[d] + layout.chunk[d] - 1) / layout.chunk[d];
        const std::uint64_t maxDim = d < space.maxDims().size() && space.maxDims()[d] != ~std::uint64_t{0} ? std::max(space.maxDims()[d], dims[d]) : dims[d];
        maxCounts[d] = (maxDim + layout.chunk[d] - 1) / layout.chunk[d];
    }
    const auto totalChunks = checked_product(counts, std::uint64_t{1} << 40);
    if (!totalChunks) {
        return damaged("chunked dataset (too many chunks)");
    }
    if (layout.address == kUndefinedAddress) {
        return out; // nothing written yet
    }

    switch (layout.index) {
        case HDF5ChunkIndex::BTreeV1: {
            std::vector<std::pair<std::uint64_t, int>> pending = {{layout.address, -1}};
            std::set<std::uint64_t> visited;
            const std::uint64_t keySize = 4 + 4 + 8 * (rank + 1);
            std::uint64_t budget = 16 * fileSize + (std::uint64_t{1} << 20);
            while (!pending.empty()) {
                const auto [node, expectedLevel] = pending.back();
                pending.pop_back();
                if (!visited.insert(node).second || visited.size() > *totalChunks + 64) {
                    return damaged("chunk B-tree (cycle)");
                }
                auto head = read(node, 8 + 2 * offsetSize);
                if (!head) {
                    return std::unexpected(head.error());
                }
                Cursor n(*head, offsetSize, lengthSize);
                if (!n.signature("TREE") || n.u8() != 1) {
                    return damaged("chunk B-tree node");
                }
                const std::uint8_t level = n.u8();
                const std::uint16_t entries = n.u16();
                if (level > kMaxTreeDepth || (expectedLevel >= 0 && level != expectedLevel)) {
                    return damaged("chunk B-tree (levels)");
                }
                const std::uint64_t bodySize = entries * (keySize + offsetSize) + keySize;
                if (bodySize > budget) {
                    return damaged("chunk B-tree (more nodes than the file holds)");
                }
                budget -= bodySize;
                auto body = read(node + 8 + 2 * offsetSize, bodySize);
                if (!body) {
                    return std::unexpected(body.error());
                }
                Cursor k(*body, offsetSize, lengthSize);
                for (std::uint16_t i = 0; i < entries; ++i) {
                    Chunk chunk;
                    chunk.size = k.u32();
                    chunk.filterMask = k.u32();
                    for (std::size_t d = 0; d <= rank; ++d) {
                        const std::uint64_t o = k.u64();
                        if (d < rank) {
                            chunk.offset.push_back(o);
                        }
                    }
                    chunk.address = k.offset();
                    if (level > 0) {
                        pending.emplace_back(chunk.address, level - 1);
                    } else {
                        out.push_back(std::move(chunk));
                    }
                }
                if (!k.ok()) {
                    return damaged("chunk B-tree node");
                }
            }
            break;
        }
        case HDF5ChunkIndex::SingleChunk: {
            Chunk chunk;
            chunk.offset.assign(rank, 0);
            chunk.address = layout.address;
            chunk.size = (layout.flags & 0x2u) != 0 ? layout.singleFilteredSize : chunkBytes;
            chunk.filterMask = layout.singleFilterMask;
            out.push_back(std::move(chunk));
            break;
        }
        case HDF5ChunkIndex::Implicit: {
            const auto maxTotal = checked_product(maxCounts, std::uint64_t{1} << 40);
            if (!maxTotal || *maxTotal > fileSize / std::max<std::uint64_t>(chunkBytes, 1)) {
                return damaged("implicit chunk index (more chunks than the file holds)");
            }
            for (std::uint64_t i = 0; i < *maxTotal; ++i) {
                Chunk chunk;
                chunk.offset = chunk_origin(i, maxCounts, layout.chunk);
                chunk.address = layout.address + i * chunkBytes;
                chunk.size = chunkBytes;
                out.push_back(std::move(chunk));
            }
            break;
        }
        case HDF5ChunkIndex::FixedArray: {
            // Header: "FAHD", version, client ID, entry size, page bits, maximum entries, data block address, checksum
            const std::uint64_t headerSize = 4 + 1 + 1 + 1 + 1 + lengthSize + offsetSize + 4;
            auto header = read(layout.address, headerSize);
            if (!header) {
                return std::unexpected(header.error());
            }
            Cursor h(*header, offsetSize, lengthSize);
            if (!h.signature("FAHD") || h.u8() != 0) {
                return damaged("fixed array header");
            }
            const std::uint8_t client = h.u8();
            const std::uint8_t entrySize = h.u8();
            const std::uint8_t pageBits = h.u8();
            const std::uint64_t entries = h.length();
            const std::uint64_t dataBlock = h.offset();
            const std::uint32_t sum = h.u32();
            if (!h.ok() || sum != lookup3(std::span<const std::byte>(*header).first(headerSize - 4))) {
                return damaged("fixed array header (checksum)");
            }
            if (client > 1 || entrySize < offsetSize + (client == 1 ? 5u : 0u) || pageBits > 32 || entries > checked_product(maxCounts, ~std::uint64_t{0}).value_or(0)) {
                return damaged("fixed array header");
            }
            const std::uint64_t pageSize = std::uint64_t{1} << pageBits;
            const bool paged = entries > pageSize;
            const std::uint64_t pages = (entries + pageSize - 1) / pageSize;
            const std::uint64_t prefix = 4 + 1 + 1 + offsetSize + (paged ? (pages + 7) / 8 : 0);
            if (entries > fileSize / entrySize) {
                return damaged("fixed array (entries beyond the file)");
            }
            auto block = read(dataBlock, prefix + (paged ? 0 : entries * entrySize) + 4);
            if (!block) {
                return std::unexpected(block.error());
            }
            Cursor b(*block, offsetSize, lengthSize);
            if (!b.signature("FADB") || b.u8() != 0 || b.u8() != client) {
                return damaged("fixed array data block");
            }
            b.offset();
            const std::span<const std::byte> bitmap = paged ? b.bytes((pages + 7) / 8) : std::span<const std::byte>();
            const auto decodeEntry = [&](Cursor& e, std::uint64_t index) {
                Chunk chunk;
                chunk.address = e.offset();
                chunk.size = chunkBytes;
                if (client == 1) {
                    chunk.size = e.unsignedOf(entrySize - offsetSize - 4u);
                    chunk.filterMask = e.u32();
                }
                chunk.offset = chunk_origin(index, maxCounts, layout.chunk);
                if (chunk.address != kUndefinedAddress) {
                    out.push_back(std::move(chunk));
                }
            };
            if (!paged) {
                for (std::uint64_t i = 0; i < entries; ++i) {
                    decodeEntry(b, i);
                }
                const std::size_t checked = b.position();
                if (!b.ok() || b.u32() != lookup3(std::span<const std::byte>(*block).first(checked))) {
                    return damaged("fixed array data block (checksum)");
                }
            } else {
                const std::size_t checked = b.position();
                if (!b.ok() || b.u32() != lookup3(std::span<const std::byte>(*block).first(checked))) {
                    return damaged("fixed array data block (checksum)");
                }
                std::uint64_t pageAddress = dataBlock + prefix + 4;
                for (std::uint64_t p = 0; p < pages; ++p) {
                    const std::uint64_t inPage = std::min(pageSize, entries - p * pageSize);
                    if (bit_set(bitmap, p)) {
                        auto page = read(pageAddress, inPage * entrySize + 4);
                        if (!page) {
                            return std::unexpected(page.error());
                        }
                        Cursor pc(*page, offsetSize, lengthSize);
                        for (std::uint64_t i = 0; i < inPage; ++i) {
                            decodeEntry(pc, p * pageSize + i);
                        }
                        const std::size_t pageChecked = pc.position();
                        if (!pc.ok() || pc.u32() != lookup3(std::span<const std::byte>(*page).first(pageChecked))) {
                            return damaged("fixed array page (checksum)");
                        }
                    }
                    pageAddress += inPage * entrySize + 4;
                }
            }
            break;
        }
        case HDF5ChunkIndex::ExtensibleArray: {
            // The unlimited dimension is the slowest varying of the linear chunk index (HDF5 swizzles it to the front)
            std::size_t unlimited = 0;
            for (std::size_t d = 0; d < rank; ++d) {
                if (d < space.maxDims().size() && space.maxDims()[d] == ~std::uint64_t{0}) {
                    unlimited = d;
                    break;
                }
            }
            std::vector<std::size_t> order = {unlimited};
            for (std::size_t d = 0; d < rank; ++d) {
                if (d != unlimited) {
                    order.push_back(d);
                }
            }
            std::vector<std::uint64_t> swizzledCounts(rank);
            std::vector<std::uint64_t> swizzledChunk(rank);
            for (std::size_t k = 0; k < rank; ++k) {
                swizzledCounts[k] = maxCounts[order[k]];
                swizzledChunk[k] = layout.chunk[order[k]];
            }
            const auto toChunk = [&](std::uint64_t index, Chunk chunk) {
                const std::vector<std::uint64_t> swizzled = chunk_origin(index, swizzledCounts, swizzledChunk);
                chunk.offset.assign(rank, 0);
                for (std::size_t k = 0; k < rank; ++k) {
                    chunk.offset[order[k]] = swizzled[k];
                }
                if (chunk.address != kUndefinedAddress && chunk.offset[unlimited] < dims[unlimited]) {
                    out.push_back(std::move(chunk));
                }
            };
            // The total chunk count bounds what the arrays can hold
            swizzledCounts[0] = std::numeric_limits<std::uint32_t>::max();

            // Header: "EAHD", version, client ID, element size, maximum index bits, index block elements, minimum data
            // block elements, minimum super block data block pointers, data block page bits, six counts, index block
            // address, checksum
            const std::uint64_t headerSize = 4 + 1 + 1 + 6 + 6 * std::uint64_t{lengthSize} + offsetSize + 4;
            auto header = read(layout.address, headerSize);
            if (!header) {
                return std::unexpected(header.error());
            }
            Cursor h(*header, offsetSize, lengthSize);
            if (!h.signature("EAHD") || h.u8() != 0) {
                return damaged("extensible array header");
            }
            const std::uint8_t client = h.u8();
            const std::uint8_t entrySize = h.u8();
            const std::uint8_t maxIndexBits = h.u8();
            const std::uint8_t indexElements = h.u8();
            const std::uint8_t minDataElements = h.u8();
            const std::uint8_t minPointers = h.u8();
            const std::uint8_t pageBits = h.u8();
            for (int k = 0; k < 4; ++k) {
                h.length();
            }
            h.length(); // maximum index set
            h.length(); // elements realized
            const std::uint64_t indexBlock = h.offset();
            const std::uint32_t sum = h.u32();
            if (!h.ok() || sum != lookup3(std::span<const std::byte>(*header).first(headerSize - 4))) {
                return damaged("extensible array header (checksum)");
            }
            if (client > 1 || entrySize < offsetSize + (client == 1 ? 5u : 0u) || maxIndexBits == 0 || maxIndexBits > 64 || minDataElements == 0 || (minDataElements & (minDataElements - 1)) != 0 || minPointers == 0 || (minPointers & (minPointers - 1)) != 0 || pageBits > 32 || log2_floor(minDataElements) > maxIndexBits) {
                return damaged("extensible array header");
            }
            if (indexBlock == kUndefinedAddress) {
                break;
            }
            const auto decodeEntry = [&](Cursor& e) {
                Chunk chunk;
                chunk.address = e.offset();
                chunk.size = chunkBytes;
                if (client == 1) {
                    chunk.size = e.unsignedOf(entrySize - offsetSize - 4u);
                    chunk.filterMask = e.u32();
                }
                return chunk;
            };
            // Super blocks: super block s has 2^(s/2) data blocks of 2^((s+1)/2) * minDataElements elements
            const unsigned superBlocks = 1 + maxIndexBits - log2_floor(minDataElements);
            std::vector<std::uint64_t> dataBlocks(superBlocks);
            std::vector<std::uint64_t> dataElements(superBlocks);
            for (unsigned s = 0; s < superBlocks; ++s) {
                dataBlocks[s] = std::uint64_t{1} << std::min(s / 2, 62u);
                dataElements[s] = (std::uint64_t{1} << std::min((s + 1) / 2, 40u)) * minDataElements;
            }
            const unsigned indexSuperBlocks = 2 * log2_floor(minPointers);
            const std::uint64_t indexDataBlockAddresses = 2 * (std::uint64_t{minPointers} - 1);
            const std::uint64_t indexSuperBlockAddresses = superBlocks > indexSuperBlocks ? superBlocks - indexSuperBlocks : 0;
            const std::size_t blockOffsetBytes = (maxIndexBits + 7) / 8;
            const std::uint64_t pageElements = std::uint64_t{1} << pageBits;

            auto iblock = read(indexBlock, 4 + 1 + 1 + offsetSize + std::uint64_t{indexElements} * entrySize + (indexDataBlockAddresses + indexSuperBlockAddresses) * offsetSize + 4);
            if (!iblock) {
                return std::unexpected(iblock.error());
            }
            Cursor ib(*iblock, offsetSize, lengthSize);
            if (!ib.signature("EAIB") || ib.u8() != 0 || ib.u8() != client) {
                return damaged("extensible array index block");
            }
            ib.offset();
            std::uint64_t index = 0;
            for (std::uint8_t i = 0; i < indexElements; ++i, ++index) {
                toChunk(index, decodeEntry(ib));
            }
            std::vector<std::uint64_t> directBlocks;
            for (std::uint64_t i = 0; i < indexDataBlockAddresses; ++i) {
                directBlocks.push_back(ib.offset());
            }
            std::vector<std::uint64_t> secondaryBlocks;
            for (std::uint64_t i = 0; i < indexSuperBlockAddresses; ++i) {
                secondaryBlocks.push_back(ib.offset());
            }
            const std::size_t checked = ib.position();
            if (!ib.ok() || ib.u32() != lookup3(std::span<const std::byte>(*iblock).first(checked))) {
                return damaged("extensible array index block (checksum)");
            }
            // Reads one data block of @p count elements; a paged one has its pages after its header
            const auto readDataBlock = [&](std::uint64_t address, std::uint64_t count, std::uint64_t first, std::span<const std::byte> pageBitmap, std::uint64_t pageBitBase) -> Expected<void> {
                if (count > fileSize / entrySize) {
                    return damaged("extensible array data block");
                }
                const bool paged = count > pageElements;
                const std::uint64_t prefix = 4 + 1 + 1 + offsetSize + blockOffsetBytes;
                auto dblock = read(address, prefix + (paged ? 0 : count * entrySize) + 4);
                if (!dblock) {
                    return std::unexpected(dblock.error());
                }
                Cursor db(*dblock, offsetSize, lengthSize);
                if (!db.signature("EADB") || db.u8() != 0 || db.u8() != client) {
                    return damaged("extensible array data block");
                }
                db.offset();
                db.unsignedOf(blockOffsetBytes);
                if (!paged) {
                    for (std::uint64_t i = 0; i < count; ++i) {
                        toChunk(first + i, decodeEntry(db));
                    }
                }
                const std::size_t blockChecked = db.position();
                if (!db.ok() || db.u32() != lookup3(std::span<const std::byte>(*dblock).first(blockChecked))) {
                    return damaged("extensible array data block (checksum)");
                }
                if (paged) {
                    const std::uint64_t pages = count / pageElements;
                    std::uint64_t pageAddress = address + prefix + 4;
                    for (std::uint64_t p = 0; p < pages; ++p) {
                        if (bit_set(pageBitmap, pageBitBase + p)) {
                            auto page = read(pageAddress, pageElements * entrySize + 4);
                            if (!page) {
                                return std::unexpected(page.error());
                            }
                            Cursor pc(*page, offsetSize, lengthSize);
                            for (std::uint64_t i = 0; i < pageElements; ++i) {
                                toChunk(first + p * pageElements + i, decodeEntry(pc));
                            }
                            const std::size_t pageChecked = pc.position();
                            if (!pc.ok() || pc.u32() != lookup3(std::span<const std::byte>(*page).first(pageChecked))) {
                                return damaged("extensible array page (checksum)");
                            }
                        }
                        pageAddress += pageElements * entrySize + 4;
                    }
                }
                return {};
            };
            std::size_t block = 0;
            for (unsigned s = 0; s < indexSuperBlocks && s < superBlocks; ++s) {
                for (std::uint64_t k = 0; k < dataBlocks[s]; ++k, ++block) {
                    if (block < directBlocks.size() && directBlocks[block] != kUndefinedAddress) {
                        auto done = readDataBlock(directBlocks[block], dataElements[s], index, {}, 0);
                        if (!done) {
                            return std::unexpected(done.error());
                        }
                    }
                    index += dataElements[s];
                }
            }
            // Unallocated trailing blocks describe future capacity, not storage that must fit in this file.
            while (!secondaryBlocks.empty() && secondaryBlocks.back() == kUndefinedAddress) {
                secondaryBlocks.pop_back();
            }
            for (std::uint64_t i = 0; i < secondaryBlocks.size(); ++i) {
                const unsigned s = indexSuperBlocks + static_cast<unsigned>(i);
                const std::uint64_t first = index;
                if (dataBlocks[s] > fileSize || dataElements[s] > (std::uint64_t{1} << 40)) {
                    return damaged("extensible array super block");
                }
                index += dataBlocks[s] * dataElements[s];
                if (secondaryBlocks[i] == kUndefinedAddress) {
                    continue;
                }
                // Secondary block: "EASB", version, client ID, header address, block offset, page bitmap, data blocks
                // HDF5 reserves whole bytes per data block but packs the page bits consecutively.
                const std::uint64_t pagesPerBlock = dataElements[s] > pageElements ? dataElements[s] / pageElements : 0;
                const std::uint64_t bitmapBytes = dataBlocks[s] * ((pagesPerBlock + 7) / 8);
                auto sblock = read(secondaryBlocks[i], 4 + 1 + 1 + offsetSize + blockOffsetBytes + bitmapBytes + dataBlocks[s] * offsetSize + 4);
                if (!sblock) {
                    return std::unexpected(sblock.error());
                }
                Cursor sb(*sblock, offsetSize, lengthSize);
                if (!sb.signature("EASB") || sb.u8() != 0 || sb.u8() != client) {
                    return damaged("extensible array super block");
                }
                sb.offset();
                sb.unsignedOf(blockOffsetBytes);
                const std::span<const std::byte> bitmap = sb.bytes(bitmapBytes);
                std::vector<std::uint64_t> addresses;
                for (std::uint64_t k = 0; k < dataBlocks[s]; ++k) {
                    addresses.push_back(sb.offset());
                }
                const std::size_t sbChecked = sb.position();
                if (!sb.ok() || sb.u32() != lookup3(std::span<const std::byte>(*sblock).first(sbChecked))) {
                    return damaged("extensible array super block (checksum)");
                }
                for (std::uint64_t k = 0; k < addresses.size(); ++k) {
                    if (addresses[k] == kUndefinedAddress) {
                        continue;
                    }
                    auto done = readDataBlock(addresses[k], dataElements[s], first + k * dataElements[s], bitmap, k * pagesPerBlock);
                    if (!done) {
                        return std::unexpected(done.error());
                    }
                }
            }
            break;
        }
        case HDF5ChunkIndex::BTreeV2: {
            auto records = btree2Records(layout.address, filtered ? 11 : 10);
            if (!records) {
                return std::unexpected(records.error());
            }
            for (const std::vector<std::byte>& record : *records) {
                Cursor r(record, offsetSize, lengthSize);
                Chunk chunk;
                chunk.address = r.offset();
                chunk.size = chunkBytes;
                if (filtered) {
                    const std::size_t fixed = offsetSize + 4 + 8 * rank;
                    if (record.size() <= fixed) {
                        return damaged("chunk record");
                    }
                    chunk.size = r.unsignedOf(record.size() - fixed);
                    chunk.filterMask = r.u32();
                }
                for (std::size_t d = 0; d < rank; ++d) {
                    chunk.offset.push_back(r.u64() * layout.chunk[d]);
                }
                if (!r.ok()) {
                    return damaged("chunk record");
                }
                out.push_back(std::move(chunk));
            }
            break;
        }
        case HDF5ChunkIndex::None:
            return damaged("chunked layout without an index");
    }
    for (const Chunk& chunk : out) {
        for (std::size_t d = 0; d < rank; ++d) {
            if (chunk.offset[d] % layout.chunk[d] != 0) {
                return damaged("chunk offset");
            }
        }
    }
    return out;
}

//=============================================================================================================

Expected<std::vector<std::byte>> HDF5FileData::readElements(const HDF5ObjectData& holder, const HDF5Datatype& type, const HDF5Dataspace& space, std::span<const std::uint64_t> start, std::span<const std::uint64_t> count)
{
    const std::size_t elementSize = type.size();
    const std::vector<std::uint64_t>& dims = space.dims();
    const std::size_t rank = dims.size();
    if (start.size() != rank || count.size() != rank) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("HDF5: the block has {} dimensions, the dataset {}", start.size(), rank)));
    }
    for (std::size_t d = 0; d < rank; ++d) {
        if (start[d] > dims[d] || count[d] > dims[d] - start[d]) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("HDF5: the block exceeds dimension {} of size {}", d, dims[d])));
        }
    }
    if (space.kind() == HDF5DataspaceKind::Null) {
        return std::vector<std::byte>();
    }
    const auto elements = checked_product(count);
    if (elementSize == 0 || !elements || *elements > kMaxElementBytes / elementSize) {
        return damaged("dataset (too large to read at once)");
    }
    const std::uint64_t total = *elements * elementSize;
    // Deflate expands at most 1032:1; a larger dataset comes from a damaged size (read it in blocks)
    if (total > fileSize * 1100 + (std::uint64_t{16} << 20)) {
        return damaged(std::format("dataset ({} bytes from a file of {})", total, fileSize));
    }

    auto layout = layoutOf(holder);
    if (!layout) {
        return std::unexpected(layout.error());
    }
    // The fill value of unwritten elements
    std::vector<std::byte> fill(elementSize, std::byte{0});
    for (const Message& m : holder.messages) {
        if (m.type != kFillValue && m.type != kFillValueOld) {
            continue;
        }
        Cursor c(m.data, offsetSize, lengthSize);
        bool defined = true;
        if (m.type == kFillValue) {
            const std::uint8_t version = c.u8();
            if (version == 1 || version == 2) {
                c.u8();
                c.u8();
                defined = c.u8() != 0;
            } else if (version == 3) {
                const std::uint8_t flags = c.u8();
                defined = (flags & 0x20u) != 0;
            } else {
                defined = false;
            }
        }
        if (defined) {
            const std::uint32_t size = c.u32();
            const std::span<const std::byte> value = c.bytes(size);
            if (c.ok() && size == elementSize && type.typeClass() != HDF5TypeClass::VariableLength) {
                fill.assign(value.begin(), value.end());
            }
        }
        break;
    }
    std::vector<std::byte> out(static_cast<std::size_t>(total));
    for (std::size_t i = 0; i < out.size(); i += elementSize) {
        std::copy(fill.begin(), fill.end(), out.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (total == 0) {
        return out;
    }
    const auto fullElements = checked_product(dims);
    if (!fullElements) {
        return damaged("dataspace (too many elements)");
    }

    // Copies the part of the block that lies in a source array of shape @p shape at element @p origin
    const auto copyFrom = [&](std::span<const std::byte> source, std::span<const std::uint64_t> origin, std::span<const std::uint64_t> shape) {
        if (rank == 0) {
            std::copy_n(source.begin(), std::min(source.size(), out.size()), out.begin());
            return;
        }
        std::vector<std::uint64_t> lo(rank);
        std::vector<std::uint64_t> hi(rank);
        for (std::size_t d = 0; d < rank; ++d) {
            lo[d] = std::max(origin[d], start[d]);
            hi[d] = std::min(origin[d] + shape[d], start[d] + count[d]);
            if (lo[d] >= hi[d]) {
                return;
            }
        }
        std::vector<std::uint64_t> at = lo;
        const std::uint64_t run = (hi[rank - 1] - lo[rank - 1]) * elementSize;
        while (true) {
            std::uint64_t src = 0;
            std::uint64_t dst = 0;
            for (std::size_t d = 0; d < rank; ++d) {
                src = src * shape[d] + (at[d] - origin[d]);
                dst = dst * count[d] + (at[d] - start[d]);
            }
            src *= elementSize;
            dst *= elementSize;
            if (src + run <= source.size()) {
                std::copy_n(source.begin() + static_cast<std::ptrdiff_t>(src), run, out.begin() + static_cast<std::ptrdiff_t>(dst));
            }
            std::size_t d = rank - 1;
            while (d-- > 0) {
                if (++at[d] < hi[d]) {
                    break;
                }
                at[d] = lo[d];
            }
            if (d == static_cast<std::size_t>(-1)) {
                return;
            }
        }
    };
    const std::vector<std::uint64_t> zero(rank, 0);

    switch (layout->layoutClass) {
        case HDF5Layout::Compact:
            if (layout->compact.size() < *fullElements * elementSize) {
                return damaged("compact dataset (fewer bytes than elements)");
            }
            copyFrom(layout->compact, zero, dims);
            return out;
        case HDF5Layout::Contiguous: {
            if (layout->address == kUndefinedAddress) {
                return out;
            }
            const std::uint64_t size = *fullElements * elementSize;
            if (layout->size != ~std::uint64_t{0} && layout->size < size) {
                return damaged("contiguous dataset (fewer bytes than elements)");
            }
            const bool whole = std::equal(count.begin(), count.end(), dims.begin());
            if (whole || rank == 0) {
                auto bytes = read(layout->address, size);
                if (!bytes) {
                    return std::unexpected(bytes.error());
                }
                return bytes;
            }
            // One read per run along the last dimension
            std::vector<std::uint64_t> at(start.begin(), start.end());
            const std::uint64_t run = count[rank - 1] * elementSize;
            std::uint64_t dst = 0;
            while (true) {
                std::uint64_t src = 0;
                for (std::size_t d = 0; d < rank; ++d) {
                    src = src * dims[d] + at[d];
                }
                auto bytes = read(layout->address + src * elementSize, run);
                if (!bytes) {
                    return std::unexpected(bytes.error());
                }
                std::copy(bytes->begin(), bytes->end(), out.begin() + static_cast<std::ptrdiff_t>(dst));
                dst += run;
                std::size_t d = rank - 1;
                while (d-- > 0) {
                    if (++at[d] < start[d] + count[d]) {
                        break;
                    }
                    at[d] = start[d];
                }
                if (d == static_cast<std::size_t>(-1)) {
                    return out;
                }
            }
        }
        case HDF5Layout::Chunked: {
            auto pipeline = filtersOf(holder);
            if (!pipeline) {
                return std::unexpected(pipeline.error());
            }
            auto all = chunks(*layout, space, elementSize, !pipeline->empty());
            if (!all) {
                return std::unexpected(all.error());
            }
            const std::uint64_t chunkBytes = *checked_product(layout->chunk) * elementSize;
            for (const Chunk& chunk : *all) {
                bool overlaps = true;
                for (std::size_t d = 0; d < rank; ++d) {
                    overlaps = overlaps && chunk.offset[d] < start[d] + count[d] && chunk.offset[d] + layout->chunk[d] > start[d];
                }
                if (!overlaps || chunk.address == kUndefinedAddress) {
                    continue;
                }
                // A chunk is stored in full and deflate expands at most 1032:1, so a chunk larger than the file
                // allows is damaged; refused before a filter allocates it
                if (chunk.size > fileSize || chunkBytes > fileSize * 1100 + (std::uint64_t{16} << 20)) {
                    return damaged(std::format("chunk ({} bytes from a file of {})", chunkBytes, fileSize));
                }
                auto stored = read(chunk.address, chunk.size);
                if (!stored) {
                    return std::unexpected(stored.error());
                }
                std::vector<std::byte> data = *std::move(stored);
                for (std::size_t f = pipeline->size(); f-- > 0;) {
                    if ((chunk.filterMask & (1u << f)) != 0) {
                        continue;
                    }
                    const Filter& filter = (*pipeline)[f];
                    switch (filter.id) {
                        case static_cast<std::uint16_t>(HDF5Filter::Deflate): {
                            auto inflated = deflate_decompress(data, chunkBytes, chunkBytes + 64);
                            if (!inflated) {
                                return damaged(std::format("deflated chunk at {}", chunk.address));
                            }
                            data = *std::move(inflated);
                            break;
                        }
                        case static_cast<std::uint16_t>(HDF5Filter::Shuffle): {
                            const std::size_t es = filter.clientData.empty() ? elementSize : filter.clientData.front();
                            if (es > 1) {
                                const std::size_t n = data.size() / es;
                                std::vector<std::byte> unshuffled(data.size());
                                for (std::size_t b = 0; b < es; ++b) {
                                    for (std::size_t i = 0; i < n; ++i) {
                                        unshuffled[i * es + b] = data[b * n + i];
                                    }
                                }
                                std::copy(data.begin() + static_cast<std::ptrdiff_t>(n * es), data.end(), unshuffled.begin() + static_cast<std::ptrdiff_t>(n * es));
                                data = std::move(unshuffled);
                            }
                            break;
                        }
                        case static_cast<std::uint16_t>(HDF5Filter::Fletcher32): {
                            if (data.size() < 4) {
                                return damaged("Fletcher-32 chunk");
                            }
                            const std::size_t n = data.size() - 4;
                            Cursor c(std::span<const std::byte>(data).subspan(n));
                            const std::uint32_t stored32 = c.u32();
                            const std::uint32_t computed = fletcher32(std::span<const std::byte>(data).first(n));
                            // Files of HDF5 before 1.6.3 on big-endian machines stored the bytes reversed
                            if (stored32 != computed && stored32 != std::byteswap(computed)) {
                                return damaged(std::format("chunk at {} (Fletcher-32 checksum)", chunk.address));
                            }
                            data.resize(n);
                            break;
                        }
                        case static_cast<std::uint16_t>(HDF5Filter::ScaleOffset): {
                            auto decoded = scale_offset_decode(data, filter.clientData, chunkBytes);
                            if (!decoded) {
                                return std::unexpected(decoded.error());
                            }
                            data = *std::move(decoded);
                            break;
                        }
                        default:
                            return unsupported(std::format("the filter {} (of the chunk at {})", filter.id, chunk.address));
                    }
                }
                if (data.size() < chunkBytes) {
                    return damaged(std::format("chunk at {} ({} of {} bytes)", chunk.address, data.size(), chunkBytes));
                }
                copyFrom(data, chunk.offset, layout->chunk);
            }
            return out;
        }
        case HDF5Layout::Virtual:
            return unsupported("a virtual dataset");
    }
    return out;
}
