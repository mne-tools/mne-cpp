//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of HDF5Writer, HDF5WriteGroup and HDF5WriteDataset: superblock version 0, version 1 object
 *           headers, symbol-table groups, global heap strings and chunk B-trees (HDF5 File Format Specification 3.0).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_writer.h"
#include "hdf5_format_p.h"

#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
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

constexpr std::size_t kOffset = 8;
constexpr std::size_t kLength = 8;
constexpr std::uint16_t kGroupLeafK = 4;
constexpr std::uint16_t kGroupInternalK = 16;
constexpr std::uint16_t kChunkK = 32;
constexpr std::uint64_t kHeapFreeNull = 1;         // H5HL_FREE_NULL: no free block in a local heap
constexpr std::uint64_t kGlobalHeapMinimum = 4096; // the smallest global heap collection libhdf5 makes

std::unexpected<Error> invalid(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("HDF5 writer: {}", what)));
}

std::unexpected<Error> unsupported(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Unsupported, std::format("HDF5 writer: {} is not supported", what)));
}

/** Appends @p value little-endian in @p bytes bytes; bytes beyond its eight are zero. */
void put(std::vector<std::byte>& out, std::uint64_t value, std::size_t bytes)
{
    for (std::size_t i = 0; i < bytes; ++i) {
        out.push_back(i < 8 ? static_cast<std::byte>((value >> (8 * i)) & 0xFFu) : std::byte{0});
    }
}

void put_ordered(std::vector<std::byte>& out, std::uint64_t value, std::size_t bytes, HDF5ByteOrder order)
{
    for (std::size_t i = 0; i < bytes; ++i) {
        const std::size_t shift = 8 * (order == HDF5ByteOrder::BigEndian ? bytes - 1 - i : i);
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
    }
}

void put_text(std::vector<std::byte>& out, std::string_view text)
{
    for (const char c : text) {
        out.push_back(static_cast<std::byte>(c));
    }
}

void pad8(std::vector<std::byte>& out, std::size_t start = 0)
{
    while ((out.size() - start) % 8 != 0) {
        out.push_back(std::byte{0});
    }
}

void poke(std::vector<std::byte>& out, std::size_t at, std::uint64_t value, std::size_t bytes)
{
    for (std::size_t i = 0; i < bytes; ++i) {
        out[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
    }
}

bool valid_name(std::string_view name)
{
    return !name.empty() && name != "." && name.find('/') == std::string_view::npos && name.find('\0') == std::string_view::npos;
}

/** Where a variable-length string is in the global heap. */
struct HeapRef
{
    std::uint64_t collection = 0;
    std::uint32_t index = 0;
    std::uint32_t length = 0;
};

/** Assembles the file: blocks appended at 8-byte aligned addresses. */
class FileBuilder
{
public:
    FileBuilder()
    {
        m_out.resize(96); // the superblock, written last
    }

    std::uint64_t append(const std::vector<std::byte>& block)
    {
        pad8(m_out);
        const std::uint64_t address = m_out.size();
        m_out.insert(m_out.end(), block.begin(), block.end());
        return address;
    }

    std::vector<std::byte>& bytes()
    {
        return m_out;
    }

    // Variable-length strings, in the order the writing pass meets them
    std::vector<std::string> pendingStrings;
    std::vector<HeapRef> heapRefs;
    std::size_t nextRef = 0;
    bool collecting = true;

private:
    std::vector<std::byte> m_out;
};

std::uint64_t count_of(const HDF5Value& value)
{
    return value.size();
}

/** The stored bytes of the elements of @p value (variable-length strings as global heap IDs). */
Expected<std::vector<std::byte>> encode_elements(const HDF5Value& value, FileBuilder& file)
{
    const HDF5Datatype& type = value.datatype();
    const std::uint64_t count = count_of(value);
    std::vector<std::byte> out;
    const auto mismatch = [&](std::size_t have) -> Expected<std::vector<std::byte>> {
        return invalid(std::format("a value of shape with {} elements has {} ({})", count, have, type.description()));
    };
    switch (type.typeClass()) {
        case HDF5TypeClass::FixedPoint: {
            const std::size_t size = type.size();
            if (size < 1 || size > 8) {
                return unsupported(std::format("an integer of {} bytes", size));
            }
            if (value.kind() == HDF5ValueKind::Unsigned) {
                if (value.unsignedIntegers().size() != count) {
                    return mismatch(value.unsignedIntegers().size());
                }
                for (const std::uint64_t u : value.unsignedIntegers()) {
                    if (size < 8 && u >> (8 * size) != 0) {
                        return invalid(std::format("{} does not fit {}", u, type.description()));
                    }
                    put_ordered(out, u, size, type.byteOrder());
                }
            } else if (value.kind() == HDF5ValueKind::Integer) {
                if (value.integers().size() != count) {
                    return mismatch(value.integers().size());
                }
                for (const std::int64_t i : value.integers()) {
                    if (size < 8) {
                        const std::int64_t lo = type.isSigned() ? -(std::int64_t{1} << (8 * size - 1)) : 0;
                        const std::int64_t hi = type.isSigned() ? (std::int64_t{1} << (8 * size - 1)) - 1 : (std::int64_t{1} << (8 * size)) - 1;
                        if (i < lo || i > hi) {
                            return invalid(std::format("{} does not fit {}", i, type.description()));
                        }
                    } else if (!type.isSigned() && i < 0) {
                        return invalid(std::format("{} does not fit {}", i, type.description()));
                    }
                    put_ordered(out, static_cast<std::uint64_t>(i), size, type.byteOrder());
                }
            } else {
                return invalid(std::format("integers stored as {}", type.description()));
            }
            return out;
        }
        case HDF5TypeClass::FloatingPoint: {
            if (value.kind() != HDF5ValueKind::Float) {
                return invalid(std::format("a value of another kind stored as {}", type.description()));
            }
            if (value.floats().size() != count) {
                return mismatch(value.floats().size());
            }
            for (const double d : value.floats()) {
                if (type.size() == 8) {
                    put_ordered(out, std::bit_cast<std::uint64_t>(d), 8, type.byteOrder());
                } else if (type.size() == 4) {
                    put_ordered(out, std::bit_cast<std::uint32_t>(static_cast<float>(d)), 4, type.byteOrder());
                } else {
                    return unsupported(std::format("writing {}", type.description()));
                }
            }
            return out;
        }
        case HDF5TypeClass::Compound: {
            if (!type.isComplex() || value.kind() != HDF5ValueKind::Complex) {
                return unsupported("writing compounds other than h5py's complex numbers");
            }
            if (value.floats().size() != 2 * count) {
                return mismatch(value.floats().size() / 2);
            }
            const HDF5Datatype& part = type.memberType(0);
            for (const double d : value.floats()) {
                if (part.size() == 8) {
                    put_ordered(out, std::bit_cast<std::uint64_t>(d), 8, part.byteOrder());
                } else {
                    put_ordered(out, std::bit_cast<std::uint32_t>(static_cast<float>(d)), 4, part.byteOrder());
                }
            }
            return out;
        }
        case HDF5TypeClass::Enum: {
            if (value.kind() != HDF5ValueKind::Bool && value.kind() != HDF5ValueKind::Enum) {
                return invalid(std::format("a value of another kind stored as {}", type.description()));
            }
            if (value.integers().size() != count) {
                return mismatch(value.integers().size());
            }
            for (const std::int64_t i : value.integers()) {
                put_ordered(out, static_cast<std::uint64_t>(i), type.size(), type.byteOrder());
            }
            return out;
        }
        case HDF5TypeClass::String:
        case HDF5TypeClass::Opaque: {
            if (value.strings().size() != count) {
                return mismatch(value.strings().size());
            }
            const char pad = type.typeClass() == HDF5TypeClass::String && type.padding() == HDF5StringPadding::SpacePadded ? ' ' : '\0';
            for (const std::string& s : value.strings()) {
                if (s.size() > type.size() || (type.typeClass() == HDF5TypeClass::Opaque && s.size() != type.size())) {
                    return invalid(std::format("\"{}\" does not fit {}", s.substr(0, 32), type.description()));
                }
                put_text(out, s);
                for (std::size_t k = s.size(); k < type.size(); ++k) {
                    out.push_back(static_cast<std::byte>(pad));
                }
            }
            return out;
        }
        case HDF5TypeClass::VariableLength: {
            if (!type.isVariableString() || value.kind() != HDF5ValueKind::String) {
                return unsupported("writing variable-length sequences");
            }
            if (value.strings().size() != count) {
                return mismatch(value.strings().size());
            }
            for (const std::string& s : value.strings()) {
                if (s.size() > std::numeric_limits<std::uint32_t>::max() - 16) {
                    return invalid("a string beyond 4 GiB");
                }
                if (file.collecting) {
                    file.pendingStrings.push_back(s);
                    put(out, 0, 16);
                    continue;
                }
                const HeapRef ref = file.heapRefs.at(file.nextRef++);
                put(out, ref.length, 4);
                put(out, ref.collection, kOffset);
                put(out, ref.index, 4);
            }
            return out;
        }
        default:
            return unsupported(std::format("writing {}", type.description()));
    }
}

/** The bytes of an object header (version 1) with these messages. */
Expected<std::vector<std::byte>> object_header(const std::vector<std::pair<std::uint16_t, std::vector<std::byte>>>& messages)
{
    std::vector<std::byte> body;
    for (const auto& [type, data] : messages) {
        const std::size_t size = (data.size() + 7) / 8 * 8;
        if (size > 0xFFFF) {
            return unsupported(std::format("a header message of {} bytes (an attribute or compact value above 64 KiB)", data.size()));
        }
        put(body, type, 2);
        put(body, size, 2);
        put(body, type == kDatatype ? 1 : 0, 1); // the datatype is constant
        put(body, 0, 3);
        body.insert(body.end(), data.begin(), data.end());
        pad8(body);
    }
    std::vector<std::byte> out;
    put(out, 1, 1);
    put(out, 0, 1);
    put(out, messages.size(), 2);
    put(out, 1, 4);
    put(out, body.size(), 4);
    put(out, 0, 4);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

/** An attribute message (version 1). */
Expected<std::vector<std::byte>> attribute_message(const std::string& name, const HDF5Value& value, FileBuilder& file)
{
    auto data = encode_elements(value, file);
    if (!data) {
        return std::unexpected(data.error());
    }
    const std::vector<std::byte> type = HDF5DatatypeCodec::encode(value.datatype());
    const HDF5Dataspace space = value.isNull() ? HDF5Dataspace::null() : (value.shape().empty() ? HDF5Dataspace::scalar() : HDF5Dataspace::simple(value.shape()));
    const std::vector<std::byte> spaceBytes = HDF5DatatypeCodec::encodeSpace(space);
    std::vector<std::byte> out;
    put(out, 1, 1);
    put(out, 0, 1);
    put(out, name.size() + 1, 2);
    put(out, type.size(), 2);
    put(out, spaceBytes.size(), 2);
    std::size_t start = out.size();
    put_text(out, name);
    out.push_back(std::byte{0});
    pad8(out, start);
    start = out.size();
    out.insert(out.end(), type.begin(), type.end());
    pad8(out, start);
    start = out.size();
    out.insert(out.end(), spaceBytes.begin(), spaceBytes.end());
    pad8(out, start);
    out.insert(out.end(), data->begin(), data->end());
    return out;
}

Expected<void> check_names(const std::vector<std::string>& names, std::string_view what)
{
    std::vector<std::string> sorted = names;
    std::sort(sorted.begin(), sorted.end());
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (!valid_name(sorted[i])) {
            return invalid(std::format("the {} name \"{}\" (empty, \".\", or with \"/\")", what, sorted[i]));
        }
        if (i > 0 && sorted[i] == sorted[i - 1]) {
            return invalid(std::format("two {}s named \"{}\"", what, sorted[i]));
        }
    }
    return {};
}

/** A version 1 B-tree over @p children with @p keys (keys.size() == children.size() + 1); returns the root. */
std::uint64_t write_btree(FileBuilder& file, std::uint8_t type, std::size_t keySize, std::size_t capacity, std::vector<std::vector<std::byte>> keys, std::vector<std::uint64_t> children)
{
    std::uint8_t level = 0;
    while (true) {
        const std::size_t nodes = std::max<std::size_t>(1, (children.size() + capacity - 1) / capacity);
        std::vector<std::uint64_t> addresses;
        std::vector<std::vector<std::byte>> parentKeys;
        const std::size_t nodeSize = 8 + 2 * kOffset + (capacity + 1) * keySize + capacity * kOffset;
        std::vector<std::size_t> siblingFields;
        for (std::size_t n = 0; n < nodes; ++n) {
            const std::size_t first = n * capacity;
            const std::size_t last = std::min(children.size(), first + capacity);
            std::vector<std::byte> node;
            put_text(node, "TREE");
            put(node, type, 1);
            put(node, level, 1);
            put(node, last - first, 2);
            put(node, kUndefinedAddress, kOffset); // left sibling, set below
            put(node, kUndefinedAddress, kOffset); // right sibling
            for (std::size_t i = first; i < last; ++i) {
                node.insert(node.end(), keys[i].begin(), keys[i].end());
                put(node, children[i], kOffset);
            }
            node.insert(node.end(), keys[last].begin(), keys[last].end());
            node.resize(nodeSize, std::byte{0});
            addresses.push_back(file.append(node));
            parentKeys.push_back(keys[first]);
        }
        parentKeys.push_back(keys.back());
        for (std::size_t n = 0; n < nodes; ++n) {
            std::vector<std::byte>& bytes = file.bytes();
            if (n > 0) {
                poke(bytes, addresses[n] + 8, addresses[n - 1], kOffset);
            }
            if (n + 1 < nodes) {
                poke(bytes, addresses[n] + 8 + kOffset, addresses[n + 1], kOffset);
            }
        }
        if (nodes == 1) {
            return addresses.front();
        }
        children = std::move(addresses);
        keys = std::move(parentKeys);
        ++level;
    }
}

/** Writes the global heap collections of the strings the collecting pass met. */
void write_global_heap(FileBuilder& file)
{
    std::size_t i = 0;
    const std::vector<std::string>& strings = file.pendingStrings;
    while (i < strings.size()) {
        // One collection: as many strings as fit 1 MiB and 65535 indexes
        std::vector<std::byte> body;
        const std::size_t first = i;
        std::uint32_t index = 1;
        while (i < strings.size() && index < 0xFFFF && (body.empty() || body.size() + strings[i].size() < (std::size_t{1} << 20))) {
            put(body, index, 2);
            put(body, 0, 2);
            put(body, 0, 4);
            put(body, strings[i].size(), kLength);
            put_text(body, strings[i]);
            pad8(body);
            ++index;
            ++i;
        }
        // Room for the free-space object, and at least the 4 KiB libhdf5 gives a collection
        const std::uint64_t used = 8 + kLength + body.size();
        const std::uint64_t size = std::max<std::uint64_t>(kGlobalHeapMinimum, (used + 16 + 7) / 8 * 8);
        std::vector<std::byte> collection;
        put_text(collection, "GCOL");
        put(collection, 1, 1);
        put(collection, 0, 3);
        put(collection, size, kLength);
        collection.insert(collection.end(), body.begin(), body.end());
        // The free space: object 0, its size counting its own header
        const std::uint64_t free = size - collection.size();
        if (free >= 16) {
            put(collection, 0, 2);
            put(collection, 0, 2);
            put(collection, 0, 4);
            put(collection, free, kLength);
        }
        collection.resize(static_cast<std::size_t>(size), std::byte{0});
        const std::uint64_t address = file.append(collection);
        for (std::size_t k = first; k < i; ++k) {
            file.heapRefs.push_back({address, static_cast<std::uint32_t>(k - first + 1), static_cast<std::uint32_t>(strings[k].size())});
        }
    }
}

/** Writes a dataset and returns the address of its object header. */
Expected<std::uint64_t> write_dataset(FileBuilder& file, const HDF5WriteDataset& dataset)
{
    const HDF5Value& value = dataset.value();
    const HDF5DatasetOptions& options = dataset.options();
    const HDF5Datatype& type = value.datatype();
    std::vector<std::string> attributeNames;
    for (const auto& [name, attributeValue] : dataset.attributes()) {
        attributeNames.push_back(name);
    }
    if (auto names = check_names(attributeNames, "attribute"); !names) {
        return std::unexpected(names.error());
    }
    auto raw = encode_elements(value, file);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    std::vector<std::pair<std::string, HDF5Value>> attributes = dataset.attributes();
    std::sort(attributes.begin(), attributes.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::vector<std::byte>> attributeMessages;
    for (const auto& [name, attributeValue] : attributes) {
        auto message = attribute_message(name, attributeValue, file);
        if (!message) {
            return std::unexpected(message.error());
        }
        attributeMessages.push_back(*std::move(message));
    }
    if (file.collecting) {
        return 0;
    }

    const std::vector<std::uint64_t>& dims = value.shape();
    const std::size_t rank = dims.size();
    const std::size_t elementSize = type.size();
    const bool empty = value.isNull() || count_of(value) == 0;
    const bool filtered = options.deflate_level >= 0 || options.shuffle;
    const bool chunked = !empty && rank > 0 && (filtered || !options.chunk_shape.empty());
    std::vector<std::uint64_t> chunk = options.chunk_shape.empty() ? dims : options.chunk_shape;
    if (chunked) {
        if (chunk.size() != rank || std::any_of(chunk.begin(), chunk.end(), [](std::uint64_t d) { return d == 0 || d > 0xFFFFFFFFu; })) {
            return invalid("the chunk shape (its rank differs from the value's, or a dimension is 0)");
        }
        const auto chunkElements = checked_product(chunk);
        if (!chunkElements || *chunkElements * elementSize > 0xFFFFFFFFu) {
            return invalid("the chunk shape (a chunk of 4 GiB or more)");
        }
    }
    if (options.deflate_level > 9) {
        return invalid("the deflate level (0 to 9)");
    }

    std::vector<std::pair<std::uint16_t, std::vector<std::byte>>> messages;
    const HDF5Dataspace space = value.isNull() ? HDF5Dataspace::null() : (rank == 0 ? HDF5Dataspace::scalar() : HDF5Dataspace::simple(dims));
    messages.emplace_back(kDataspace, HDF5DatatypeCodec::encodeSpace(space));
    messages.emplace_back(kDatatype, HDF5DatatypeCodec::encode(type));
    // Fill value, version 2: allocated late (contiguous) or incrementally (chunked), written if set, not defined
    messages.emplace_back(kFillValue, std::vector<std::byte>{std::byte{2}, std::byte{static_cast<std::uint8_t>(chunked ? 3 : 2)}, std::byte{2}, std::byte{0}});

    std::vector<std::byte> layout;
    put(layout, 3, 1);
    if (!chunked) {
        put(layout, 1, 1);
        if (empty) {
            put(layout, kUndefinedAddress, kOffset);
            put(layout, 0, kLength);
        } else {
            put(layout, file.append(*raw), kOffset);
            put(layout, raw->size(), kLength);
        }
    } else {
        // Chunks in row-major order of the chunk grid, the edge chunks padded to the full chunk shape
        std::vector<std::uint64_t> counts(rank);
        for (std::size_t d = 0; d < rank; ++d) {
            counts[d] = (dims[d] + chunk[d] - 1) / chunk[d];
        }
        const std::uint64_t chunkElements = *checked_product(chunk);
        const std::uint64_t chunks = *checked_product(counts);
        std::vector<std::vector<std::byte>> keys;
        std::vector<std::uint64_t> addresses;
        std::vector<std::uint64_t> origin(rank, 0);
        const auto key = [rank](std::uint64_t storedSize, const std::vector<std::uint64_t>& offset) {
            std::vector<std::byte> k;
            put(k, storedSize, 4);
            put(k, 0, 4);
            for (std::size_t d = 0; d < rank; ++d) {
                put(k, offset[d], 8);
            }
            put(k, 0, 8);
            return k;
        };
        for (std::uint64_t c = 0; c < chunks; ++c) {
            std::uint64_t rest = c;
            for (std::size_t d = rank; d-- > 0;) {
                origin[d] = (rest % counts[d]) * chunk[d];
                rest /= counts[d];
            }
            std::vector<std::byte> data(static_cast<std::size_t>(chunkElements * elementSize), std::byte{0});
            for (std::uint64_t e = 0; e < chunkElements; ++e) {
                std::uint64_t r = e;
                std::uint64_t flat = 0;
                bool inside = true;
                std::vector<std::uint64_t> at(rank);
                for (std::size_t d = rank; d-- > 0;) {
                    at[d] = origin[d] + r % chunk[d];
                    r /= chunk[d];
                    inside = inside && at[d] < dims[d];
                }
                if (!inside) {
                    continue;
                }
                for (std::size_t d = 0; d < rank; ++d) {
                    flat = flat * dims[d] + at[d];
                }
                std::memcpy(data.data() + e * elementSize, raw->data() + flat * elementSize, elementSize);
            }
            if (options.shuffle && elementSize > 1) {
                std::vector<std::byte> shuffled(data.size());
                const std::size_t n = data.size() / elementSize;
                for (std::size_t b = 0; b < elementSize; ++b) {
                    for (std::size_t i = 0; i < n; ++i) {
                        shuffled[b * n + i] = data[i * elementSize + b];
                    }
                }
                data = std::move(shuffled);
            }
            if (options.deflate_level >= 0) {
                data = deflate_compress(data, options.deflate_level);
                if (data.empty()) {
                    return std::unexpected(Error(ErrorCode::Io, "HDF5 writer: deflate failed"));
                }
            }
            keys.push_back(key(data.size(), origin));
            addresses.push_back(file.append(data));
        }
        std::vector<std::uint64_t> end(rank);
        for (std::size_t d = 0; d < rank; ++d) {
            end[d] = origin[d] + chunk[d];
        }
        keys.push_back(key(0, end));
        const std::uint64_t root = write_btree(file, 1, 8 + 8 * (rank + 1), 2 * kChunkK, std::move(keys), std::move(addresses));
        put(layout, 2, 1);
        put(layout, rank + 1, 1);
        put(layout, root, kOffset);
        for (std::size_t d = 0; d < rank; ++d) {
            put(layout, chunk[d], 4);
        }
        put(layout, elementSize, 4);
        if (filtered) {
            // Filter pipeline version 1: shuffle (its element size), then deflate (its level); both optional
            std::vector<std::byte> pipeline;
            put(pipeline, 1, 1);
            put(pipeline, (options.shuffle ? 1 : 0) + (options.deflate_level >= 0 ? 1 : 0), 1);
            put(pipeline, 0, 6);
            const auto filter = [&pipeline](std::uint16_t id, std::uint32_t parameter) {
                put(pipeline, id, 2);
                put(pipeline, 0, 2);
                put(pipeline, 1, 2);
                put(pipeline, 1, 2);
                put(pipeline, parameter, 4);
                put(pipeline, 0, 4);
            };
            if (options.shuffle) {
                filter(static_cast<std::uint16_t>(HDF5Filter::Shuffle), static_cast<std::uint32_t>(elementSize));
            }
            if (options.deflate_level >= 0) {
                filter(static_cast<std::uint16_t>(HDF5Filter::Deflate), static_cast<std::uint32_t>(options.deflate_level));
            }
            messages.emplace_back(kFilterPipeline, std::move(pipeline));
        }
    }
    messages.emplace_back(kLayout, std::move(layout));
    for (std::vector<std::byte>& message : attributeMessages) {
        messages.emplace_back(kAttribute, std::move(message));
    }
    auto header = object_header(messages);
    if (!header) {
        return std::unexpected(header.error());
    }
    return file.append(*header);
}

/** Writes a group and returns (object header, B-tree, local heap). */
Expected<std::array<std::uint64_t, 3>> write_group(FileBuilder& file, const HDF5WriteGroup& group, int depth)
{
    if (depth > kMaxTreeDepth) {
        return invalid("groups nested too deeply");
    }
    std::vector<std::string> names;
    for (const auto& [name, child] : group.groups()) {
        names.push_back(name);
    }
    for (const auto& [name, child] : group.datasets()) {
        names.push_back(name);
    }
    if (auto checked = check_names(names, "link"); !checked) {
        return std::unexpected(checked.error());
    }
    std::vector<std::string> attributeNames;
    for (const auto& [name, value] : group.attributes()) {
        attributeNames.push_back(name);
    }
    if (auto checked = check_names(attributeNames, "attribute"); !checked) {
        return std::unexpected(checked.error());
    }
    // Children first, by name
    std::vector<std::pair<std::string, std::uint64_t>> links;
    std::vector<std::pair<const std::string*, const HDF5WriteGroup*>> groups;
    for (const auto& [name, child] : group.groups()) {
        groups.emplace_back(&name, child.get());
    }
    std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) { return *a.first < *b.first; });
    for (const auto& [name, child] : groups) {
        auto written = write_group(file, *child, depth + 1);
        if (!written) {
            return std::unexpected(written.error());
        }
        links.emplace_back(*name, (*written)[0]);
    }
    std::vector<std::pair<const std::string*, const HDF5WriteDataset*>> datasets;
    for (const auto& [name, child] : group.datasets()) {
        datasets.emplace_back(&name, child.get());
    }
    std::sort(datasets.begin(), datasets.end(), [](const auto& a, const auto& b) { return *a.first < *b.first; });
    for (const auto& [name, child] : datasets) {
        auto written = write_dataset(file, *child);
        if (!written) {
            return std::unexpected(written.error());
        }
        links.emplace_back(*name, *written);
    }
    std::vector<std::pair<std::string, HDF5Value>> attributes = group.attributes();
    std::sort(attributes.begin(), attributes.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::vector<std::byte>> attributeMessages;
    for (const auto& [name, value] : attributes) {
        auto message = attribute_message(name, value, file);
        if (!message) {
            return std::unexpected(message.error());
        }
        attributeMessages.push_back(*std::move(message));
    }
    if (file.collecting) {
        return std::array<std::uint64_t, 3>{0, 0, 0};
    }
    std::sort(links.begin(), links.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    // The local heap: the empty name at 0, the link names, and a free block at the end
    std::vector<std::byte> segment(8, std::byte{0});
    std::vector<std::uint64_t> nameOffsets;
    for (const auto& [name, address] : links) {
        nameOffsets.push_back(segment.size());
        const std::size_t start = segment.size();
        put_text(segment, name);
        segment.push_back(std::byte{0});
        pad8(segment, start);
    }
    const std::uint64_t freeBlock = segment.size();
    put(segment, kHeapFreeNull, kLength);
    put(segment, 2 * kLength, kLength);
    std::vector<std::byte> heap;
    put_text(heap, "HEAP");
    put(heap, 0, 4);
    put(heap, segment.size(), kLength);
    put(heap, freeBlock, kLength);
    const std::size_t segmentAddressAt = heap.size();
    put(heap, 0, kOffset);
    const std::uint64_t heapAddress = file.append(heap);
    const std::uint64_t segmentAddress = file.append(segment);
    poke(file.bytes(), heapAddress + segmentAddressAt, segmentAddress, kOffset);

    // Symbol table nodes of up to 2 * leaf K entries, under a B-tree keyed by the largest name of each node
    const std::size_t perNode = 2 * kGroupLeafK;
    std::vector<std::uint64_t> nodes;
    std::vector<std::vector<std::byte>> keys;
    const auto key = [](std::uint64_t offset) {
        std::vector<std::byte> k;
        put(k, offset, kLength);
        return k;
    };
    keys.push_back(key(0));
    for (std::size_t first = 0; first < links.size(); first += perNode) {
        const std::size_t last = std::min(links.size(), first + perNode);
        std::vector<std::byte> node;
        put_text(node, "SNOD");
        put(node, 1, 1);
        put(node, 0, 1);
        put(node, last - first, 2);
        for (std::size_t i = first; i < last; ++i) {
            put(node, nameOffsets[i], kOffset);
            put(node, links[i].second, kOffset);
            put(node, 0, 4 + 4 + 16);
        }
        node.resize(8 + perNode * (2 * kOffset + 24), std::byte{0});
        nodes.push_back(file.append(node));
        keys.push_back(key(nameOffsets[last - 1]));
    }
    const std::uint64_t btree = write_btree(file, 0, kLength, 2 * kGroupInternalK, std::move(keys), std::move(nodes));

    std::vector<std::pair<std::uint16_t, std::vector<std::byte>>> messages;
    std::vector<std::byte> table;
    put(table, btree, kOffset);
    put(table, heapAddress, kOffset);
    messages.emplace_back(kSymbolTable, std::move(table));
    for (std::vector<std::byte>& message : attributeMessages) {
        messages.emplace_back(kAttribute, std::move(message));
    }
    auto header = object_header(messages);
    if (!header) {
        return std::unexpected(header.error());
    }
    return std::array<std::uint64_t, 3>{file.append(*header), btree, heapAddress};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5WriteDataset
//=============================================================================================================

void HDF5WriteDataset::setAttribute(std::string_view name, HDF5Value value)
{
    for (auto& [existing, existingValue] : m_attributes) {
        if (existing == name) {
            existingValue = std::move(value);
            return;
        }
    }
    m_attributes.emplace_back(std::string(name), std::move(value));
}

//=============================================================================================================

const HDF5Value& HDF5WriteDataset::value() const
{
    return m_value;
}

//=============================================================================================================

const HDF5DatasetOptions& HDF5WriteDataset::options() const
{
    return m_options;
}

//=============================================================================================================

const std::vector<std::pair<std::string, HDF5Value>>& HDF5WriteDataset::attributes() const
{
    return m_attributes;
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5WriteGroup
//=============================================================================================================

HDF5WriteGroup::HDF5WriteGroup() = default;

HDF5WriteGroup::~HDF5WriteGroup() = default;

HDF5WriteGroup::HDF5WriteGroup(HDF5WriteGroup&&) noexcept = default;

HDF5WriteGroup& HDF5WriteGroup::operator=(HDF5WriteGroup&&) noexcept = default;

//=============================================================================================================

HDF5WriteGroup& HDF5WriteGroup::createGroup(std::string_view name)
{
    m_groups.emplace_back(std::string(name), std::make_unique<HDF5WriteGroup>());
    return *m_groups.back().second;
}

//=============================================================================================================

HDF5WriteDataset& HDF5WriteGroup::createDataset(std::string_view name, HDF5Value value, HDF5DatasetOptions options)
{
    auto dataset = std::make_unique<HDF5WriteDataset>();
    dataset->m_value = std::move(value);
    dataset->m_options = std::move(options);
    m_datasets.emplace_back(std::string(name), std::move(dataset));
    return *m_datasets.back().second;
}

//=============================================================================================================

void HDF5WriteGroup::setAttribute(std::string_view name, HDF5Value value)
{
    for (auto& [existing, existingValue] : m_attributes) {
        if (existing == name) {
            existingValue = std::move(value);
            return;
        }
    }
    m_attributes.emplace_back(std::string(name), std::move(value));
}

//=============================================================================================================

const std::vector<std::pair<std::string, std::unique_ptr<HDF5WriteGroup>>>& HDF5WriteGroup::groups() const
{
    return m_groups;
}

//=============================================================================================================

const std::vector<std::pair<std::string, std::unique_ptr<HDF5WriteDataset>>>& HDF5WriteGroup::datasets() const
{
    return m_datasets;
}

//=============================================================================================================

const std::vector<std::pair<std::string, HDF5Value>>& HDF5WriteGroup::attributes() const
{
    return m_attributes;
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Writer
//=============================================================================================================

HDF5WriteGroup& HDF5Writer::root()
{
    return m_root;
}

//=============================================================================================================

Expected<std::vector<std::byte>> HDF5Writer::toBytes() const
{
    FileBuilder file;
    // First pass: check everything and collect the variable-length strings; then the global heap, then the objects
    auto checked = write_group(file, m_root, 0);
    if (!checked) {
        return std::unexpected(checked.error());
    }
    file.collecting = false;
    write_global_heap(file);
    auto root = write_group(file, m_root, 0);
    if (!root) {
        return std::unexpected(root.error());
    }
    std::vector<std::byte>& out = file.bytes();
    pad8(out);

    // Superblock version 0 (II.A): signature, versions, sizes, B-tree K, flags, addresses, root symbol table entry
    std::vector<std::byte> superblock;
    for (const std::uint8_t b : std::array<std::uint8_t, 8>{0x89, 'H', 'D', 'F', '\r', '\n', 0x1a, '\n'}) {
        superblock.push_back(std::byte{b});
    }
    put(superblock, 0, 4);
    put(superblock, 0, 1); // shared header message format
    put(superblock, kOffset, 1);
    put(superblock, kLength, 1);
    put(superblock, 0, 1);
    put(superblock, kGroupLeafK, 2);
    put(superblock, kGroupInternalK, 2);
    put(superblock, 0, 4);
    put(superblock, 0, kOffset);                 // base address
    put(superblock, kUndefinedAddress, kOffset); // free-space info
    put(superblock, out.size(), kOffset);        // end of file
    put(superblock, kUndefinedAddress, kOffset); // driver information
    put(superblock, 0, kOffset);                 // root: link name offset
    put(superblock, (*root)[0], kOffset);
    put(superblock, 1, 4); // cache type 1: the root's B-tree and local heap follow
    put(superblock, 0, 4);
    put(superblock, (*root)[1], kOffset);
    put(superblock, (*root)[2], kOffset);
    std::copy(superblock.begin(), superblock.end(), out.begin());
    return std::move(out);
}

//=============================================================================================================

Expected<void> HDF5Writer::write(const std::filesystem::path& path) const
{
    auto bytes = toBytes();
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream || !stream.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()))) {
        return std::unexpected(Error(ErrorCode::Io, std::format("HDF5 writer: cannot write {}", utf8_from_path(path))));
    }
    return {};
}
