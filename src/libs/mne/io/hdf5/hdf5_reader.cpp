//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The metadata of HDF5 files (HDF5 File Format Specification 3.0, parts II to IV.A): superblock, object
 *           headers, groups (symbol tables and link messages), attributes, local, global and fractal heaps,
 *           version 1 and 2 B-trees.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_format_p.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <format>
#include <tuple>
#include <utility>
#include <variant>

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

constexpr std::array<std::uint8_t, 8> kSignature = {0x89, 'H', 'D', 'F', '\r', '\n', 0x1a, '\n'};

std::unexpected<Error> damaged(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("HDF5: damaged {}", what)));
}

std::unexpected<Error> unsupported(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Unsupported, std::format("HDF5: {} is not supported", what)));
}

std::uint32_t rot(std::uint32_t x, int k)
{
    return (x << k) | (x >> (32 - k));
}

/** Decodes a link message (IV.A.2.g). */
Expected<Link> decode_link(Cursor& c)
{
    Link link;
    const std::uint8_t version = c.u8();
    const std::uint8_t flags = c.u8();
    if (version != 1) {
        return damaged("link message");
    }
    std::uint8_t type = 0;
    if ((flags & 0x08u) != 0) {
        type = c.u8();
    }
    if ((flags & 0x04u) != 0) {
        link.creationOrder = static_cast<std::int64_t>(c.u64());
    }
    if ((flags & 0x10u) != 0) {
        c.u8();
    }
    const std::uint64_t nameLength = c.unsignedOf(std::size_t{1} << (flags & 0x3u));
    // The name read before c.ok() is asked: the arguments of a call are unsequenced, and MSVC evaluated the length
    // first, taking the length of a name beyond the message (and reading past it) where clang took 0
    const std::span<const std::byte> name = c.bytes(nameLength);
    link.name = c.ok() ? std::string(reinterpret_cast<const char*>(name.data()), name.size()) : std::string();
    if (type == 0) {
        link.hard = true;
        link.address = c.offset();
        link.kind = HDF5ObjectKind::Unknown;
    } else if (type == 1) {
        const std::uint16_t length = c.u16();
        link.target = c.text(length);
        link.kind = HDF5ObjectKind::SoftLink;
    } else if (type == 64) {
        const std::uint16_t length = c.u16();
        const std::span<const std::byte> info = c.bytes(length);
        if (!info.empty()) {
            // Version and flags in one byte, then the file name and the object path
            Cursor inner(info.subspan(1));
            const std::string fileName = inner.cstring();
            link.target = fileName + ":" + inner.cstring();
        }
        link.kind = HDF5ObjectKind::ExternalLink;
    } else {
        return damaged(std::format("link of type {}", type));
    }
    if (!c.ok() || link.name.empty()) {
        return damaged("link message");
    }
    return link;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::uint32_t mne::hdf5_detail::lookup3(std::span<const std::byte> data, std::uint32_t initval)
{
    std::uint32_t a = 0xdeadbeef + static_cast<std::uint32_t>(data.size()) + initval;
    std::uint32_t b = a;
    std::uint32_t c = a;
    const auto byte = [&data](std::size_t i) {
        return std::uint32_t{std::to_integer<std::uint8_t>(data[i])};
    };
    std::size_t length = data.size();
    std::size_t k = 0;
    while (length > 12) {
        a += byte(k) + (byte(k + 1) << 8) + (byte(k + 2) << 16) + (byte(k + 3) << 24);
        b += byte(k + 4) + (byte(k + 5) << 8) + (byte(k + 6) << 16) + (byte(k + 7) << 24);
        c += byte(k + 8) + (byte(k + 9) << 8) + (byte(k + 10) << 16) + (byte(k + 11) << 24);
        a -= c;
        a ^= rot(c, 4);
        c += b;
        b -= a;
        b ^= rot(a, 6);
        a += c;
        c -= b;
        c ^= rot(b, 8);
        b += a;
        a -= c;
        a ^= rot(c, 16);
        c += b;
        b -= a;
        b ^= rot(a, 19);
        a += c;
        c -= b;
        c ^= rot(b, 4);
        b += a;
        length -= 12;
        k += 12;
    }
    if (length == 0) {
        return c;
    }
    // The last 1 to 12 bytes, as lookup3's switch with fall-through
    std::array<std::uint32_t, 12> tail{};
    for (std::size_t i = 0; i < length; ++i) {
        tail[i] = byte(k + i);
    }
    c += tail[8] + (tail[9] << 8) + (tail[10] << 16) + (tail[11] << 24);
    b += tail[4] + (tail[5] << 8) + (tail[6] << 16) + (tail[7] << 24);
    a += tail[0] + (tail[1] << 8) + (tail[2] << 16) + (tail[3] << 24);
    c ^= b;
    c -= rot(b, 14);
    a ^= c;
    a -= rot(c, 11);
    b ^= a;
    b -= rot(a, 25);
    c ^= b;
    c -= rot(b, 16);
    a ^= c;
    a -= rot(c, 4);
    b ^= a;
    b -= rot(a, 14);
    c ^= b;
    c -= rot(b, 24);
    return c;
}

//=============================================================================================================

std::size_t mne::hdf5_detail::bytes_needed(std::uint64_t value)
{
    return log2_floor(value) / 8 + 1;
}

//=============================================================================================================

unsigned mne::hdf5_detail::log2_floor(std::uint64_t value)
{
    return value == 0 ? 0 : static_cast<unsigned>(63 - std::countl_zero(value));
}

//=============================================================================================================

std::optional<std::uint64_t> mne::hdf5_detail::checked_product(std::span<const std::uint64_t> dims, std::uint64_t limit)
{
    std::uint64_t product = 1;
    for (const std::uint64_t d : dims) {
        if (d != 0 && product > limit / d) {
            return std::nullopt;
        }
        product *= d;
    }
    return product;
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5FileData
//=============================================================================================================

Expected<std::shared_ptr<HDF5FileData>> HDF5FileData::open(std::unique_ptr<ByteStream> source)
{
    auto file = std::make_shared<HDF5FileData>();
    file->stream = std::move(source);
    file->fileSize = file->stream->size();

    // The superblock is at 0, 512, 1024, 2048, ... (after a user block)
    std::uint64_t at = 0;
    bool found = false;
    while (at + kSignature.size() <= file->fileSize) {
        std::array<std::byte, 8> signature{};
        if (!file->stream->seek(at) || file->stream->read(signature.data(), signature.size()) != signature.size()) {
            return std::unexpected(Error(ErrorCode::Io, "HDF5: cannot read the file"));
        }
        if (std::memcmp(signature.data(), kSignature.data(), kSignature.size()) == 0) {
            found = true;
            break;
        }
        at = at == 0 ? 512 : at * 2;
    }
    if (!found) {
        return std::unexpected(Error(ErrorCode::Format, "HDF5: no HDF5 superblock signature (not an HDF5 file)"));
    }
    file->superblockOffset = at;
    file->base = at;
    std::vector<std::byte> head(static_cast<std::size_t>(std::min<std::uint64_t>(256, file->fileSize - at)));
    if (!file->stream->seek(at) || file->stream->read(head.data(), head.size()) != head.size()) {
        return std::unexpected(Error(ErrorCode::Io, "HDF5: cannot read the superblock"));
    }
    Cursor c(head);
    c.skip(8);
    const std::uint8_t version = c.u8();
    file->superblockVersion = version;
    if (version <= 1) {
        c.skip(3); // free-space, root group symbol table entry, reserved
        c.u8();    // shared header message format
        file->offsetSize = c.u8();
        file->lengthSize = c.u8();
        c.skip(1);
        file->groupLeafK = c.u16();
        file->groupInternalK = c.u16();
        c.u32(); // file consistency flags
        if (version == 1) {
            file->chunkK = c.u16();
            c.skip(2);
        }
    } else if (version <= 3) {
        file->offsetSize = c.u8();
        file->lengthSize = c.u8();
        c.u8(); // file consistency flags
    } else {
        return unsupported(std::format("superblock version {}", version));
    }
    if (!c.ok() || (file->offsetSize != 2 && file->offsetSize != 4 && file->offsetSize != 8) || (file->lengthSize != 2 && file->lengthSize != 4 && file->lengthSize != 8)) {
        return damaged("superblock (sizes of offsets and lengths)");
    }
    if (version <= 1 && (file->groupLeafK == 0 || file->groupInternalK == 0 || file->chunkK == 0)) {
        return damaged("superblock (B-tree K)");
    }
    Cursor fields(std::span<const std::byte>(head).subspan(c.position()), file->offsetSize, file->lengthSize);
    fields.offset(); // base address: HDF5 uses where the superblock is, which a later user block may have moved
    if (version <= 1) {
        fields.offset(); // free-space info
        fields.offset(); // end of file
        fields.offset(); // driver information block
        fields.offset(); // root: link name offset
        file->rootAddress = fields.offset();
    } else {
        fields.offset(); // superblock extension
        fields.offset(); // end of file
        file->rootAddress = fields.offset();
        const std::size_t checked = c.position() + fields.position();
        const std::uint32_t stored = fields.u32();
        if (fields.ok() && stored != lookup3(std::span<const std::byte>(head).first(checked))) {
            return damaged("superblock (checksum)");
        }
    }
    if (!fields.ok() || file->rootAddress == kUndefinedAddress) {
        return damaged("superblock");
    }
    auto root = file->object(file->rootAddress);
    if (!root) {
        return std::unexpected(root.error());
    }
    return file;
}

//=============================================================================================================

Expected<std::vector<std::byte>> HDF5FileData::read(std::uint64_t address, std::uint64_t size)
{
    if (address == kUndefinedAddress || address > fileSize || base > fileSize - address || size > fileSize - base - address) {
        return damaged(std::format("address {} (+{} bytes) outside the file of {} bytes", address, size, fileSize));
    }
    std::vector<std::byte> out(static_cast<std::size_t>(size));
    if (!stream->seek(base + address) || stream->read(out.data(), out.size()) != out.size()) {
        return std::unexpected(Error(ErrorCode::Io, std::format("HDF5: cannot read {} bytes at {}", size, address)));
    }
    return out;
}

//=============================================================================================================

Expected<std::vector<std::byte>> HDF5FileData::readUpTo(std::uint64_t address, std::uint64_t size)
{
    if (address == kUndefinedAddress || address > fileSize || base > fileSize - address) {
        return damaged(std::format("address {} outside the file", address));
    }
    return read(address, std::min(size, fileSize - base - address));
}

//=============================================================================================================

Expected<std::shared_ptr<const HDF5ObjectData>> HDF5FileData::object(std::uint64_t address)
{
    if (const auto it = headers.find(address); it != headers.end()) {
        return it->second;
    }
    auto prefix = readUpTo(address, 16);
    if (!prefix) {
        return std::unexpected(prefix.error());
    }
    auto data = std::make_shared<HDF5ObjectData>();
    data->address = address;
    // Blocks of messages: (address, size, version 2 continuation block)
    std::vector<std::tuple<std::uint64_t, std::uint64_t, bool>> blocks;
    std::set<std::uint64_t> visited;
    std::uint8_t flags = 0;

    Cursor p(*prefix, offsetSize, lengthSize);
    if (p.signature("OHDR")) {
        data->version = p.u8();
        flags = p.u8();
        if (data->version != 2) {
            return damaged(std::format("object header at {}", address));
        }
        std::size_t prefixSize = 6;
        if ((flags & 0x20u) != 0) {
            prefixSize += 16;
        }
        if ((flags & 0x10u) != 0) {
            prefixSize += 4;
        }
        const std::size_t sizeBytes = std::size_t{1} << (flags & 0x3u);
        auto whole = readUpTo(address, prefixSize + sizeBytes);
        if (!whole || whole->size() < prefixSize + sizeBytes) {
            return damaged(std::format("object header at {}", address));
        }
        Cursor s(*whole);
        s.seek(prefixSize);
        const std::uint64_t chunkSize = s.unsignedOf(sizeBytes);
        const std::uint64_t start = prefixSize + sizeBytes;
        auto chunk = read(address, start + chunkSize + 4);
        if (!chunk) {
            return std::unexpected(chunk.error());
        }
        Cursor sum(*chunk);
        sum.seek(static_cast<std::size_t>(start + chunkSize));
        if (sum.u32() != lookup3(std::span<const std::byte>(*chunk).first(static_cast<std::size_t>(start + chunkSize)))) {
            return damaged(std::format("object header at {} (checksum)", address));
        }
        blocks.emplace_back(address + start, chunkSize, false);
    } else {
        Cursor v1(*prefix, offsetSize, lengthSize);
        data->version = v1.u8();
        v1.u8();
        v1.u16(); // number of messages (the blocks say how many there are)
        v1.u32();
        const std::uint32_t size = v1.u32();
        if (!v1.ok() || data->version != 1) {
            return damaged(std::format("object header at {} (version {})", address, data->version));
        }
        blocks.emplace_back(address + 16, size, false);
    }

    for (std::size_t b = 0; b < blocks.size(); ++b) {
        if (b > kMaxContinuations) {
            return damaged("object header (too many continuation blocks)");
        }
        const auto [blockAddress, blockSize, isContinuation] = blocks[b];
        if (!visited.insert(blockAddress).second) {
            return damaged("object header (continuation cycle)");
        }
        auto block = read(blockAddress, blockSize);
        if (!block) {
            return std::unexpected(block.error());
        }
        std::span<const std::byte> messages = *block;
        if (data->version == 2 && isContinuation) {
            if (messages.size() < 8 || std::memcmp(messages.data(), "OCHK", 4) != 0) {
                return damaged("object header continuation block");
            }
            Cursor sum(messages.subspan(messages.size() - 4));
            if (sum.u32() != lookup3(messages.first(messages.size() - 4))) {
                return damaged("object header continuation block (checksum)");
            }
            messages = messages.subspan(4, messages.size() - 8);
        }
        Cursor c(messages, offsetSize, lengthSize);
        const std::size_t headerSize = data->version == 1 ? 8 : 4 + ((flags & 0x04u) != 0 ? 2 : 0);
        while (c.remaining() >= headerSize) {
            Message m;
            std::uint16_t size = 0;
            if (data->version == 1) {
                m.type = c.u16();
                size = c.u16();
                m.flags = c.u8();
                c.skip(3);
            } else {
                m.type = c.u8();
                size = c.u16();
                m.flags = c.u8();
                if ((flags & 0x04u) != 0) {
                    c.u16();
                }
            }
            const std::span<const std::byte> body = c.bytes(size);
            if (!c.ok()) {
                return damaged(std::format("object header at {} (message beyond its block)", address));
            }
            if (m.type == kContinuation) {
                Cursor cont(body, offsetSize, lengthSize);
                const std::uint64_t contAddress = cont.offset();
                const std::uint64_t contSize = cont.length();
                if (!cont.ok() || contAddress == kUndefinedAddress) {
                    return damaged("object header continuation message");
                }
                blocks.emplace_back(contAddress, contSize, true);
                continue;
            }
            if (m.type == kNil) {
                continue;
            }
            m.data.assign(body.begin(), body.end());
            data->messages.push_back(std::move(m));
        }
    }
    headers.emplace(address, data);
    return std::shared_ptr<const HDF5ObjectData>(data);
}

//=============================================================================================================

Expected<std::string> HDF5FileData::localHeapString(std::span<const std::byte> heapData, std::uint64_t offset) const
{
    if (offset >= heapData.size()) {
        return damaged("local heap (name offset)");
    }
    Cursor c(heapData.subspan(static_cast<std::size_t>(offset)));
    std::string name = c.cstring();
    if (!c.ok()) {
        return damaged("local heap (unterminated name)");
    }
    return name;
}

//=============================================================================================================

Expected<std::span<const Link>> HDF5FileData::links(const HDF5ObjectData& object)
{
    if (const auto it = linkCache.find(object.address); it != linkCache.end()) {
        return std::span<const Link>(it->second);
    }
    auto read = readLinks(object);
    if (!read) {
        return std::unexpected(read.error());
    }
    // MATLAB object arrays can resolve thousands of references through the same /#refs# group.
    // Keep the first occurrence of equal names first, as in the original sequential lookup.
    std::stable_sort(read->begin(), read->end(), [](const Link& a, const Link& b) { return a.name < b.name; });
    const auto entry = linkCache.emplace(object.address, std::move(*read)).first;
    return std::span<const Link>(entry->second);
}

//=============================================================================================================

Expected<std::vector<Link>> HDF5FileData::readLinks(const HDF5ObjectData& object)
{
    std::vector<Link> out;
    if (const Message* table = object.find(kSymbolTable)) {
        Cursor c(table->data, offsetSize, lengthSize);
        const std::uint64_t btree = c.offset();
        const std::uint64_t heap = c.offset();
        if (!c.ok()) {
            return damaged("symbol table message");
        }
        // The local heap: "HEAP", version 0, reserved, data segment size, free list, data segment address
        auto heapHeader = read(heap, 8 + 2 * lengthSize + offsetSize);
        if (!heapHeader) {
            return std::unexpected(heapHeader.error());
        }
        Cursor h(*heapHeader, offsetSize, lengthSize);
        if (!h.signature("HEAP")) {
            return damaged("local heap (signature)");
        }
        h.skip(4);
        const std::uint64_t segmentSize = h.length();
        h.length();
        const std::uint64_t segment = h.offset();
        auto heapData = read(segment, segmentSize);
        if (!h.ok() || !heapData) {
            return damaged("local heap");
        }
        // Walk the group B-tree (type 0) down to its symbol table nodes
        std::vector<std::pair<std::uint64_t, int>> pending = {{btree, -1}};
        std::set<std::uint64_t> visited;
        std::uint64_t budget = 16 * fileSize + (std::uint64_t{1} << 20);
        while (!pending.empty()) {
            const auto [node, expectedLevel] = pending.back();
            pending.pop_back();
            if (!visited.insert(node).second || visited.size() > 1000000) {
                return damaged("group B-tree (cycle)");
            }
            auto head = read(node, 8 + 2 * offsetSize);
            if (!head) {
                return std::unexpected(head.error());
            }
            Cursor n(*head, offsetSize, lengthSize);
            if (!n.signature("TREE") || n.u8() != 0) {
                return damaged("group B-tree node");
            }
            const std::uint8_t level = n.u8();
            const std::uint16_t entries = n.u16();
            if (level > kMaxTreeDepth || (expectedLevel >= 0 && level != expectedLevel)) {
                return damaged("group B-tree (levels)");
            }
            const std::uint64_t bodySize = std::uint64_t{entries} * (lengthSize + offsetSize) + lengthSize;
            if (bodySize > budget) {
                return damaged("group B-tree (more nodes than the file holds)");
            }
            budget -= bodySize;
            auto body = read(node + 8 + 2 * offsetSize, bodySize);
            if (!body) {
                return std::unexpected(body.error());
            }
            Cursor k(*body, offsetSize, lengthSize);
            std::vector<std::uint64_t> children;
            for (std::uint16_t i = 0; i < entries; ++i) {
                k.length();
                children.push_back(k.offset());
            }
            for (auto it = children.rbegin(); it != children.rend(); ++it) {
                if (level > 0) {
                    pending.emplace_back(*it, level - 1);
                    continue;
                }
                // A symbol table node: "SNOD", version 1, reserved, number of symbols, entries
                auto snodHead = read(*it, 8);
                if (!snodHead) {
                    return std::unexpected(snodHead.error());
                }
                Cursor s(*snodHead, offsetSize, lengthSize);
                if (!s.signature("SNOD") || s.u8() != 1) {
                    return damaged("symbol table node");
                }
                s.u8();
                const std::uint16_t symbols = s.u16();
                const std::uint64_t entrySize = 2 * std::uint64_t{offsetSize} + 24;
                auto entriesData = read(*it + 8, symbols * entrySize);
                if (!entriesData) {
                    return std::unexpected(entriesData.error());
                }
                Cursor e(*entriesData, offsetSize, lengthSize);
                for (std::uint16_t i = 0; i < symbols; ++i) {
                    const std::uint64_t nameOffset = e.offset();
                    Link link;
                    link.address = e.offset();
                    const std::uint32_t cacheType = e.u32();
                    e.u32();
                    const std::span<const std::byte> scratch = e.bytes(16);
                    auto name = localHeapString(*heapData, nameOffset);
                    if (!e.ok() || !name) {
                        return damaged("symbol table entry");
                    }
                    link.name = *name;
                    if (cacheType == 2) {
                        Cursor sc(scratch);
                        auto target = localHeapString(*heapData, sc.u32());
                        if (!target) {
                            return std::unexpected(target.error());
                        }
                        link.target = *target;
                        link.kind = HDF5ObjectKind::SoftLink;
                        link.address = kUndefinedAddress;
                    } else {
                        link.hard = true;
                    }
                    out.push_back(std::move(link));
                }
            }
        }
        return out;
    }

    for (const Message& m : object.messages) {
        if (m.type == kLink) {
            Cursor c(m.data, offsetSize, lengthSize);
            auto link = decode_link(c);
            if (!link) {
                return std::unexpected(link.error());
            }
            out.push_back(*std::move(link));
        }
    }
    if (const Message* info = object.find(kLinkInfo)) {
        Cursor c(info->data, offsetSize, lengthSize);
        c.u8();
        const std::uint8_t flags = c.u8();
        if ((flags & 0x1u) != 0) {
            c.u64();
        }
        const std::uint64_t heap = c.offset();
        const std::uint64_t nameIndex = c.offset();
        if (!c.ok()) {
            return damaged("link info message");
        }
        if (heap != kUndefinedAddress && nameIndex != kUndefinedAddress) {
            auto records = btree2Records(nameIndex, 5);
            if (!records) {
                return std::unexpected(records.error());
            }
            for (const std::vector<std::byte>& record : *records) {
                // A name record: the hash of the name (4 bytes) and the heap ID
                if (record.size() < 5) {
                    return damaged("link name record");
                }
                auto message = fractalHeapObject(heap, std::span<const std::byte>(record).subspan(4));
                if (!message) {
                    return std::unexpected(message.error());
                }
                Cursor lc(*message, offsetSize, lengthSize);
                auto link = decode_link(lc);
                if (!link) {
                    return std::unexpected(link.error());
                }
                out.push_back(*std::move(link));
            }
        }
    }
    return out;
}

//=============================================================================================================

Expected<HDF5Datatype> HDF5FileData::sharedDatatype(std::span<const std::byte> message, int depth)
{
    if (depth > kMaxNesting) {
        return damaged("shared datatype (nested too deeply)");
    }
    // A shared message: version, type, then the address of the object header that holds the datatype
    Cursor c(message, offsetSize, lengthSize);
    const std::uint8_t version = c.u8();
    const std::uint8_t type = c.u8();
    if (version == 1) {
        c.skip(6);
    } else if (version == 3 && type != 2) {
        return unsupported("a datatype in the shared object header message heap");
    } else if (version != 2 && version != 3) {
        return damaged("shared message");
    }
    const std::uint64_t address = c.offset();
    if (!c.ok()) {
        return damaged("shared message");
    }
    auto holder = object(address);
    if (!holder) {
        return std::unexpected(holder.error());
    }
    return datatypeOf(**holder, depth + 1);
}

//=============================================================================================================

Expected<HDF5Datatype> HDF5FileData::datatypeOf(const HDF5ObjectData& holder, int depth)
{
    const Message* m = holder.find(kDatatype);
    if (m == nullptr) {
        return damaged("object without a datatype message");
    }
    if ((m->flags & 0x02u) != 0) {
        return sharedDatatype(m->data, depth);
    }
    Cursor c(m->data, offsetSize, lengthSize);
    return HDF5DatatypeCodec::decode(c);
}

//=============================================================================================================

Expected<HDF5Dataspace> HDF5FileData::dataspaceOf(const HDF5ObjectData& holder)
{
    const Message* m = holder.find(kDataspace);
    if (m == nullptr) {
        return damaged("dataset without a dataspace message");
    }
    if ((m->flags & 0x02u) != 0) {
        return unsupported("a shared dataspace");
    }
    Cursor c(m->data, offsetSize, lengthSize);
    return HDF5DatatypeCodec::decodeSpace(c);
}

//=============================================================================================================

Expected<HDF5Attribute> HDF5FileData::decodeAttribute(std::span<const std::byte> message, int depth)
{
    Cursor c(message, offsetSize, lengthSize);
    const std::uint8_t version = c.u8();
    const std::uint8_t flags = c.u8();
    const std::uint16_t nameSize = c.u16();
    const std::uint16_t typeSize = c.u16();
    const std::uint16_t spaceSize = c.u16();
    if (version == 3) {
        c.u8();
    }
    if (version < 1 || version > 3 || !c.ok()) {
        return damaged("attribute message");
    }
    const auto field = [&c, version](std::uint64_t size) {
        const std::span<const std::byte> raw = c.bytes(size);
        if (version == 1) {
            c.skip((8 - size % 8) % 8);
        }
        return raw;
    };
    Cursor nameCursor(field(nameSize));
    const std::string name = nameCursor.text(nameSize);
    const std::span<const std::byte> typeBytes = field(typeSize);
    const std::span<const std::byte> spaceBytes = field(spaceSize);
    if (!c.ok()) {
        return damaged("attribute message");
    }
    Expected<HDF5Datatype> type = HDF5Datatype();
    if ((flags & 0x01u) != 0) {
        type = sharedDatatype(typeBytes, depth + 1);
    } else {
        Cursor tc(typeBytes, offsetSize, lengthSize);
        type = HDF5DatatypeCodec::decode(tc);
    }
    if (!type) {
        return std::unexpected(type.error());
    }
    if ((flags & 0x02u) != 0) {
        return unsupported("a shared dataspace");
    }
    Cursor sc(spaceBytes, offsetSize, lengthSize);
    auto space = HDF5DatatypeCodec::decodeSpace(sc);
    if (!space) {
        return std::unexpected(space.error());
    }
    const std::uint64_t elementSize = type->typeClass() == HDF5TypeClass::VariableLength ? 4 + offsetSize + 4 : type->size();
    const std::uint64_t count = space->elementCount();
    if (count != 0 && elementSize > c.remaining() / count) {
        return damaged(std::format("attribute {} (data beyond the message)", name));
    }
    const std::span<const std::byte> data = c.bytes(count * elementSize);
    return makeAttribute(shared_from_this(), name, *std::move(type), *std::move(space), std::vector<std::byte>(data.begin(), data.end()));
}

//=============================================================================================================

Expected<std::vector<HDF5Attribute>> HDF5FileData::attributes(const HDF5ObjectData& holder)
{
    std::vector<HDF5Attribute> out;
    for (const Message& m : holder.messages) {
        if (m.type == kAttribute) {
            auto attribute = decodeAttribute(m.data, 0);
            if (!attribute) {
                return std::unexpected(attribute.error());
            }
            out.push_back(*std::move(attribute));
        }
    }
    if (const Message* info = holder.find(kAttributeInfo)) {
        Cursor c(info->data, offsetSize, lengthSize);
        c.u8();
        const std::uint8_t flags = c.u8();
        if ((flags & 0x1u) != 0) {
            c.u16();
        }
        const std::uint64_t heap = c.offset();
        const std::uint64_t nameIndex = c.offset();
        if (!c.ok()) {
            return damaged("attribute info message");
        }
        if (heap != kUndefinedAddress && nameIndex != kUndefinedAddress) {
            auto records = btree2Records(nameIndex, 8);
            if (!records) {
                return std::unexpected(records.error());
            }
            for (const std::vector<std::byte>& record : *records) {
                // A name record: the heap ID (8 bytes), message flags, creation order, hash of the name
                if (record.size() < 8) {
                    return damaged("attribute name record");
                }
                auto message = fractalHeapObject(heap, std::span<const std::byte>(record).first(8));
                if (!message) {
                    return std::unexpected(message.error());
                }
                auto attribute = decodeAttribute(*message, 0);
                if (!attribute) {
                    return std::unexpected(attribute.error());
                }
                out.push_back(*std::move(attribute));
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const HDF5Attribute& a, const HDF5Attribute& b) { return a.name() < b.name(); });
    return out;
}

//=============================================================================================================

Expected<std::vector<std::byte>> HDF5FileData::globalHeapObject(std::uint64_t collection, std::uint32_t index)
{
    auto it = heaps.find(collection);
    if (it == heaps.end()) {
        // "GCOL", version 1, reserved, collection size, then the objects
        auto head = read(collection, 8 + lengthSize);
        if (!head) {
            return std::unexpected(head.error());
        }
        Cursor h(*head, offsetSize, lengthSize);
        if (!h.signature("GCOL") || h.u8() != 1) {
            return damaged("global heap collection");
        }
        h.skip(3);
        const std::uint64_t size = h.length();
        auto body = read(collection, size);
        if (!h.ok() || !body) {
            return damaged("global heap collection (size)");
        }
        std::map<std::uint16_t, std::pair<std::uint64_t, std::uint64_t>> objects;
        Cursor c(*body, offsetSize, lengthSize);
        c.skip(8 + lengthSize);
        while (c.remaining() >= 8 + std::size_t{lengthSize}) {
            const std::uint16_t objectIndex = c.u16();
            c.u16();
            c.u32();
            const std::uint64_t objectSize = c.length();
            if (objectIndex == 0) {
                break;
            }
            const std::size_t start = c.position();
            c.skip((objectSize + 7) / 8 * 8);
            if (!c.ok()) {
                // The last object may end without padding at the end of the collection
                if (objectSize <= body->size() - start) {
                    objects[objectIndex] = {collection + start, objectSize};
                }
                break;
            }
            objects[objectIndex] = {collection + start, objectSize};
        }
        it = heaps.emplace(collection, std::move(objects)).first;
    }
    const auto object = it->second.find(static_cast<std::uint16_t>(index));
    if (index > 0xFFFF || object == it->second.end()) {
        return damaged(std::format("global heap object {} of collection {}", index, collection));
    }
    return read(object->second.first, object->second.second);
}

//=============================================================================================================

Expected<std::vector<std::vector<std::byte>>> HDF5FileData::btree2Records(std::uint64_t address, std::uint8_t expectedType)
{
    // Header: "BTHD", version 0, type, node size, record size, depth, split and merge percent, root node, records in
    // the root, total records, checksum
    const std::uint64_t headerSize = 4 + 1 + 1 + 4 + 2 + 2 + 1 + 1 + offsetSize + 2 + lengthSize + 4;
    auto header = read(address, headerSize);
    if (!header) {
        return std::unexpected(header.error());
    }
    Cursor h(*header, offsetSize, lengthSize);
    if (!h.signature("BTHD") || h.u8() != 0) {
        return damaged("version 2 B-tree header");
    }
    const std::uint8_t type = h.u8();
    const std::uint32_t nodeSize = h.u32();
    const std::uint16_t recordSize = h.u16();
    const std::uint16_t depth = h.u16();
    h.skip(2);
    const std::uint64_t root = h.offset();
    const std::uint16_t rootRecords = h.u16();
    const std::uint64_t totalRecords = h.length();
    const std::uint32_t checksum = h.u32();
    if (!h.ok() || checksum != lookup3(std::span<const std::byte>(*header).first(headerSize - 4))) {
        return damaged("version 2 B-tree header (checksum)");
    }
    if (type != expectedType || recordSize == 0 || nodeSize < 16 || depth > kMaxTreeDepth || totalRecords > fileSize) {
        return damaged(std::format("version 2 B-tree header (type {}, depth {})", type, depth));
    }
    std::vector<std::vector<std::byte>> out;
    if (root == kUndefinedAddress || totalRecords == 0) {
        return out;
    }
    // The sizes of the child pointers of internal nodes (H5B2 node info): the number of records of a child in as many
    // bytes as the largest leaf needs, the total below a child in as many as the largest subtree needs
    std::vector<std::uint64_t> maxRecords(depth + 1);
    std::vector<std::uint64_t> cumulative(depth + 1);
    std::vector<std::size_t> cumulativeBytes(depth + 1, 0);
    if (nodeSize < 10 + std::uint64_t{recordSize}) {
        return damaged("version 2 B-tree header (node size)");
    }
    maxRecords[0] = (nodeSize - 10) / recordSize;
    cumulative[0] = maxRecords[0];
    const std::size_t recordCountBytes = bytes_needed(maxRecords[0]);
    for (std::size_t d = 1; d <= depth; ++d) {
        const std::size_t pointerSize = offsetSize + recordCountBytes + (d > 1 ? cumulativeBytes[d - 1] : 0);
        if (nodeSize < 10 + pointerSize + recordSize) {
            return damaged("version 2 B-tree header (node size)");
        }
        maxRecords[d] = (nodeSize - 10 - pointerSize) / (recordSize + pointerSize);
        cumulative[d] = (maxRecords[d] + 1) * cumulative[d - 1] + maxRecords[d];
        if (cumulative[d] > (std::uint64_t{1} << 56)) {
            cumulative[d] = std::uint64_t{1} << 56;
        }
        cumulativeBytes[d] = bytes_needed(cumulative[d]);
    }

    struct Pending
    {
        std::uint64_t address;
        std::uint64_t records;
        std::size_t depth;
    };
    // Depth-first, in key order: records of an internal node interleave with its children
    std::vector<std::variant<Pending, std::vector<std::byte>>> stack;
    stack.emplace_back(Pending{root, rootRecords, depth});
    std::size_t visitedNodes = 0;
    std::uint64_t budget = 16 * fileSize + (std::uint64_t{1} << 20);
    while (!stack.empty()) {
        auto item = std::move(stack.back());
        stack.pop_back();
        if (auto* record = std::get_if<std::vector<std::byte>>(&item)) {
            out.push_back(std::move(*record));
            continue;
        }
        const Pending node = std::get<Pending>(item);
        if (++visitedNodes > totalRecords + 1 || node.records > maxRecords[node.depth]) {
            return damaged("version 2 B-tree (node records)");
        }
        if (nodeSize > budget) {
            return damaged("version 2 B-tree (more nodes than the file holds)");
        }
        budget -= nodeSize;
        auto bytes = read(node.address, nodeSize);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        Cursor n(*bytes, offsetSize, lengthSize);
        const bool leaf = node.depth == 0;
        if (!n.signature(leaf ? "BTLF" : "BTIN") || n.u8() != 0 || n.u8() != type) {
            return damaged("version 2 B-tree node");
        }
        std::vector<std::vector<std::byte>> records;
        for (std::uint64_t i = 0; i < node.records; ++i) {
            const std::span<const std::byte> r = n.bytes(recordSize);
            records.emplace_back(r.begin(), r.end());
        }
        std::vector<Pending> children;
        if (!leaf) {
            for (std::uint64_t i = 0; i <= node.records; ++i) {
                Pending child{n.offset(), n.unsignedOf(recordCountBytes), node.depth - 1};
                if (node.depth > 1) {
                    n.unsignedOf(cumulativeBytes[node.depth - 1]);
                }
                children.push_back(child);
            }
        }
        const std::size_t checkedSize = n.position();
        const std::uint32_t sum = n.u32();
        if (!n.ok() || sum != lookup3(std::span<const std::byte>(*bytes).first(checkedSize))) {
            return damaged("version 2 B-tree node (checksum)");
        }
        // Push in reverse: child 0, record 0, child 1, record 1, ..., child n
        for (std::size_t i = children.size(); i-- > 0;) {
            stack.emplace_back(children[i]);
            if (i > 0) {
                stack.emplace_back(std::move(records[i - 1]));
            }
        }
        if (leaf) {
            for (std::size_t i = records.size(); i-- > 0;) {
                stack.emplace_back(std::move(records[i]));
            }
        }
    }
    return out;
}

//=============================================================================================================

Expected<std::vector<std::byte>> HDF5FileData::fractalHeapObject(std::uint64_t heapAddress, std::span<const std::byte> heapId)
{
    // Header (III.G): "FRHP", version 0, heap ID length, I/O filters' encoded length, flags, maximum size of managed
    // objects, next huge object ID, huge object B-tree, free space, free-space manager, managed space, allocated
    // managed space, direct block allocation iterator, managed objects, huge objects size and count, tiny objects size
    // and count, table width, starting block size, maximum direct block size, maximum heap size, starting rows in the
    // root indirect block, root block address, current rows in the root indirect block
    auto header = readUpTo(heapAddress, 512);
    if (!header) {
        return std::unexpected(header.error());
    }
    Cursor h(*header, offsetSize, lengthSize);
    if (!h.signature("FRHP") || h.u8() != 0) {
        return damaged("fractal heap header");
    }
    const std::uint16_t idLength = h.u16();
    const std::uint16_t filterLength = h.u16();
    const std::uint8_t flags = h.u8();
    const std::uint32_t maxManaged = h.u32();
    h.length();
    const std::uint64_t hugeTree = h.offset();
    h.length();
    h.offset();
    h.length();
    h.length();
    h.length();
    h.length();
    h.length();
    h.length();
    h.length();
    h.length();
    const std::uint16_t tableWidth = h.u16();
    const std::uint64_t startBlockSize = h.length();
    const std::uint64_t maxDirectBlockSize = h.length();
    const std::uint16_t maxHeapBits = h.u16();
    h.u16();
    const std::uint64_t rootBlock = h.offset();
    const std::uint16_t rootRows = h.u16();
    if (filterLength > 0) {
        return unsupported("a filtered fractal heap");
    }
    const std::size_t checked = h.position();
    const std::uint32_t sum = h.u32();
    if (!h.ok() || sum != lookup3(std::span<const std::byte>(*header).first(checked))) {
        return damaged("fractal heap header (checksum)");
    }
    if (tableWidth == 0 || (tableWidth & (tableWidth - 1)) != 0 || startBlockSize == 0 || (startBlockSize & (startBlockSize - 1)) != 0 || maxDirectBlockSize < startBlockSize || (maxDirectBlockSize & (maxDirectBlockSize - 1)) != 0 || maxHeapBits == 0 || maxHeapBits > 64) {
        return damaged("fractal heap header (doubling table)");
    }
    if (heapId.empty()) {
        return damaged("fractal heap ID");
    }
    Cursor id(heapId);
    const std::uint8_t first = id.u8();
    const int idType = (first >> 4) & 0x3;
    if ((first >> 6) != 0) {
        return damaged("fractal heap ID (version)");
    }
    if (idType == 2) {
        // Tiny: the object is in the ID; its length - 1 in the low 4 bits (or 12 bits when the ID is long)
        std::size_t length = (first & 0x0Fu) + 1;
        if (idLength > 18) {
            length = ((std::size_t{first} & 0x0Fu) << 8 | id.u8()) + 1;
        }
        const std::span<const std::byte> object = id.bytes(length);
        if (!id.ok()) {
            return damaged("tiny fractal heap object");
        }
        return std::vector<std::byte>(object.begin(), object.end());
    }
    if (idType == 1) {
        // Huge: stored outside the heap; the ID holds its address and length, or a key of the huge-object B-tree
        if (idLength >= 1 + offsetSize + lengthSize) {
            const std::uint64_t address = id.offset();
            const std::uint64_t length = id.length();
            if (!id.ok()) {
                return damaged("huge fractal heap object ID");
            }
            return read(address, length);
        }
        const std::uint64_t key = id.unsignedOf(std::min<std::size_t>(heapId.size() - 1, 8));
        auto records = btree2Records(hugeTree, 1);
        if (!records) {
            return std::unexpected(records.error());
        }
        for (const std::vector<std::byte>& record : *records) {
            Cursor r(record, offsetSize, lengthSize);
            const std::uint64_t address = r.offset();
            const std::uint64_t length = r.length();
            if (r.ok() && r.length() == key && r.ok()) {
                return read(address, length);
            }
        }
        return damaged("huge fractal heap object (not in its B-tree)");
    }
    if (idType != 0) {
        return damaged("fractal heap ID (type)");
    }
    const std::size_t offsetBytes = (maxHeapBits + 7) / 8;
    const std::uint64_t offset = id.unsignedOf(offsetBytes);
    const std::uint64_t length = id.unsignedOf(bytes_needed(std::min<std::uint64_t>(maxDirectBlockSize, maxManaged)));
    if (!id.ok() || length == 0 || rootBlock == kUndefinedAddress) {
        return damaged("fractal heap ID");
    }

    const unsigned startBits = log2_floor(startBlockSize);
    const unsigned widthBits = log2_floor(tableWidth);
    const unsigned maxDirectRows = log2_floor(maxDirectBlockSize) - startBits + 2;
    const auto rowSize = [startBlockSize](unsigned row) {
        return row == 0 ? startBlockSize : startBlockSize << (row - 1);
    };
    const bool checksummedDirect = (flags & 0x02u) != 0;

    std::uint64_t block = rootBlock;
    std::uint64_t blockOffset = 0; // the heap offset where the block starts
    unsigned rows = rootRows;
    std::uint64_t blockSize = startBlockSize;
    for (int level = 0; rows > 0; ++level) {
        if (level > kMaxTreeDepth || rows > 64) {
            return damaged("fractal heap (indirect blocks)");
        }
        // Indirect block: "FHIB", version, heap header address, block offset, child addresses, checksum
        const unsigned directRows = std::min(rows, maxDirectRows);
        const unsigned indirectRows = rows - directRows;
        const std::uint64_t entries = std::uint64_t{directRows + indirectRows} * tableWidth;
        const std::uint64_t size = 4 + 1 + offsetSize + offsetBytes + entries * offsetSize + 4;
        auto bytes = read(block, size);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        Cursor ib(*bytes, offsetSize, lengthSize);
        if (!ib.signature("FHIB") || ib.u8() != 0) {
            return damaged("fractal heap indirect block");
        }
        ib.offset();
        ib.unsignedOf(offsetBytes);
        std::uint64_t at = blockOffset;
        bool descended = false;
        for (unsigned row = 0; row < directRows + indirectRows && !descended; ++row) {
            const std::uint64_t entrySize = rowSize(row);
            for (unsigned col = 0; col < tableWidth; ++col) {
                const std::uint64_t child = ib.offset();
                if (!ib.ok()) {
                    return damaged("fractal heap indirect block");
                }
                if (offset >= at && offset - at < entrySize) {
                    if (child == kUndefinedAddress) {
                        return damaged("fractal heap (object in an unallocated block)");
                    }
                    block = child;
                    blockOffset = at;
                    blockSize = entrySize;
                    // A child indirect block covers entrySize bytes in rows of its own
                    rows = row < maxDirectRows ? 0 : row - widthBits;
                    descended = true;
                    break;
                }
                at += entrySize;
            }
        }
        if (!descended) {
            return damaged("fractal heap (offset beyond the heap)");
        }
    }
    // Direct block: "FHDB", version, heap header address, block offset, [checksum], objects; the heap offset of an
    // object counts from the start of its block, header included
    if (blockSize > fileSize) {
        return damaged("fractal heap direct block size");
    }
    auto direct = read(block, blockSize);
    if (!direct) {
        return std::unexpected(direct.error());
    }
    Cursor db(*direct, offsetSize, lengthSize);
    if (!db.signature("FHDB") || db.u8() != 0) {
        return damaged("fractal heap direct block");
    }
    if (checksummedDirect) {
        db.offset();
        db.unsignedOf(offsetBytes);
        const std::size_t sumAt = db.position();
        const std::uint32_t stored = db.u32();
        std::vector<std::byte> copy = *direct;
        std::fill(copy.begin() + static_cast<std::ptrdiff_t>(sumAt), copy.begin() + static_cast<std::ptrdiff_t>(sumAt + 4), std::byte{0});
        if (!db.ok() || stored != lookup3(copy)) {
            return damaged("fractal heap direct block (checksum)");
        }
    }
    const std::uint64_t within = offset - blockOffset;
    if (within >= blockSize || length > blockSize - within) {
        return damaged("fractal heap object outside its block");
    }
    return std::vector<std::byte>(direct->begin() + static_cast<std::ptrdiff_t>(within), direct->begin() + static_cast<std::ptrdiff_t>(within + length));
}

//=============================================================================================================

Expected<HDF5ObjectKind> HDF5FileData::kindOf(std::uint64_t address)
{
    auto holder = object(address);
    if (!holder) {
        return std::unexpected(holder.error());
    }
    if ((*holder)->isDataset()) {
        return HDF5ObjectKind::Dataset;
    }
    if ((*holder)->find(kDatatype) != nullptr && (*holder)->find(kDataspace) == nullptr) {
        return HDF5ObjectKind::NamedDatatype;
    }
    return HDF5ObjectKind::Group;
}

//=============================================================================================================

Expected<std::uint64_t> HDF5FileData::resolve(std::uint64_t groupAddress, std::string_view path, bool followLastSoft, int depth)
{
    if (depth > kMaxNesting) {
        return damaged("path (too many soft links)");
    }
    std::uint64_t current = path.starts_with('/') ? rootAddress : groupAddress;
    std::size_t at = 0;
    int segments = 0;
    while (at < path.size()) {
        const std::size_t next = std::min(path.find('/', at), path.size());
        const std::string_view name = path.substr(at, next - at);
        at = next + 1;
        if (name.empty() || name == ".") {
            continue;
        }
        if (++segments > 4 * kMaxTreeDepth) {
            return damaged("path (too deep)");
        }
        auto holder = object(current);
        if (!holder) {
            return std::unexpected(holder.error());
        }
        if ((*holder)->isDataset()) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("HDF5: {} is inside a dataset", path)));
        }
        auto all = links(**holder);
        if (!all) {
            return std::unexpected(all.error());
        }
        const auto link = std::lower_bound(all->begin(), all->end(), name, [](const Link& item, std::string_view key) { return item.name < key; });
        if (link == all->end() || link->name != name) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("HDF5: no object {} (at {})", path, name)));
        }
        const bool last = at >= path.size();
        if (link->kind == HDF5ObjectKind::ExternalLink) {
            return unsupported(std::format("the external link {} ({})", name, link->target));
        }
        if (link->kind == HDF5ObjectKind::SoftLink) {
            if (last && !followLastSoft) {
                return kUndefinedAddress;
            }
            auto target = resolve(current, link->target, true, depth + 1);
            if (!target) {
                return std::unexpected(target.error());
            }
            current = *target;
            continue;
        }
        current = link->address;
    }
    return current;
}

//=============================================================================================================

Expected<std::string> HDF5FileData::pathOf(std::uint64_t address)
{
    if (address == rootAddress) {
        return std::string("/");
    }
    // Breadth-first through the hard links, by name, so the shortest path wins
    std::vector<std::pair<std::uint64_t, std::string>> level = {{rootAddress, ""}};
    std::set<std::uint64_t> visited = {rootAddress};
    for (int depth = 0; depth < kMaxTreeDepth && !level.empty(); ++depth) {
        std::vector<std::pair<std::uint64_t, std::string>> next;
        for (const auto& [group, prefix] : level) {
            auto holder = object(group);
            if (!holder || (*holder)->isDataset()) {
                continue;
            }
            auto all = links(**holder);
            if (!all) {
                return std::unexpected(all.error());
            }
            for (const Link& l : *all) {
                if (!l.hard) {
                    continue;
                }
                const std::string path = prefix + "/" + l.name;
                if (l.address == address) {
                    return path;
                }
                if (visited.insert(l.address).second) {
                    next.emplace_back(l.address, path);
                }
            }
        }
        level = std::move(next);
    }
    return std::unexpected(Error(ErrorCode::NotFound, std::format("HDF5: no object at address {}", address)));
}
