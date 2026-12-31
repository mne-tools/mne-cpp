//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_format_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: the structures of the HDF5 File Format Specification 3.0 that the reader and writer share.
 *
 * Not installed. Every number read from a file goes through Cursor, which checks it against the bytes it has, and
 * through the limits below, so a damaged file gives an Error instead of a crash or an unbounded allocation.
 */

#ifndef IO_HDF5_FORMAT_P_H
#define IO_HDF5_FORMAT_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_datatype.h"
#include "hdf5_file.h"
#include "hdf5_value.h"

#include <mne/base/byte_stream.h>
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

namespace hdf5_detail
{

constexpr std::uint64_t kUndefinedAddress = ~std::uint64_t{0};
constexpr int kMaxNesting = 16;                                    // datatypes in datatypes, soft links, shared messages
constexpr int kMaxTreeDepth = 64;                                  // B-tree levels, fractal heap indirect blocks, group paths
constexpr std::size_t kMaxContinuations = 4096;                    // object header continuation blocks
constexpr std::uint64_t kMaxElementBytes = std::uint64_t{1} << 32; // one decoded dataset or attribute
constexpr std::size_t kMaxRank = 32;                               // H5S_MAX_RANK

// Message types of the HDF5 File Format Specification 3.0, IV.A.2
enum MessageType : std::uint16_t
{
    kNil = 0x0000,
    kDataspace = 0x0001,
    kLinkInfo = 0x0002,
    kDatatype = 0x0003,
    kFillValueOld = 0x0004,
    kFillValue = 0x0005,
    kLink = 0x0006,
    kExternalFiles = 0x0007,
    kLayout = 0x0008,
    kGroupInfo = 0x000A,
    kFilterPipeline = 0x000B,
    kAttribute = 0x000C,
    kComment = 0x000D,
    kModificationTimeOld = 0x000E,
    kContinuation = 0x0010,
    kSymbolTable = 0x0011,
    kModificationTime = 0x0012,
    kAttributeInfo = 0x0015,
    kReferenceCount = 0x0016
};

//=============================================================================================================
/** Reads little-endian fields from bytes and remembers whether one was out of range. */
class Cursor
{
public:
    explicit Cursor(std::span<const std::byte> data, std::uint8_t offsetSize = 8, std::uint8_t lengthSize = 8)
    : m_data(data)
    , m_offsetSize(offsetSize)
    , m_lengthSize(lengthSize)
    {
    }

    bool ok() const
    {
        return m_ok;
    }
    std::size_t position() const
    {
        return m_pos;
    }
    std::size_t remaining() const
    {
        return m_ok && m_pos <= m_data.size() ? m_data.size() - m_pos : 0;
    }
    std::size_t size() const
    {
        return m_data.size();
    }
    std::span<const std::byte> data() const
    {
        return m_data;
    }
    void fail()
    {
        m_ok = false;
    }

    void seek(std::size_t position)
    {
        if (position > m_data.size()) {
            m_ok = false;
        } else {
            m_pos = position;
        }
    }

    void skip(std::uint64_t count)
    {
        if (count > remaining()) {
            m_ok = false;
        } else {
            m_pos += static_cast<std::size_t>(count);
        }
    }

    std::uint64_t unsignedOf(std::size_t bytes)
    {
        if (bytes > 8 || bytes > remaining()) {
            m_ok = false;
            return 0;
        }
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < bytes; ++i) {
            value |= std::uint64_t{std::to_integer<std::uint8_t>(m_data[m_pos + i])} << (8 * i);
        }
        m_pos += bytes;
        return value;
    }

    std::uint8_t u8()
    {
        return static_cast<std::uint8_t>(unsignedOf(1));
    }
    std::uint16_t u16()
    {
        return static_cast<std::uint16_t>(unsignedOf(2));
    }
    std::uint32_t u32()
    {
        return static_cast<std::uint32_t>(unsignedOf(4));
    }
    std::uint64_t u64()
    {
        return unsignedOf(8);
    }

    /** An address; all bytes 0xFF is the undefined address. */
    std::uint64_t offset()
    {
        const std::uint64_t value = unsignedOf(m_offsetSize);
        return m_offsetSize < 8 && value == (std::uint64_t{1} << (8 * m_offsetSize)) - 1 ? kUndefinedAddress : value;
    }

    std::uint64_t length()
    {
        return unsignedOf(m_lengthSize);
    }

    std::span<const std::byte> bytes(std::uint64_t count)
    {
        if (count > remaining()) {
            m_ok = false;
            return {};
        }
        const std::span<const std::byte> out = m_data.subspan(m_pos, static_cast<std::size_t>(count));
        m_pos += static_cast<std::size_t>(count);
        return out;
    }

    /** A string of @p count bytes, cut at its first NUL. */
    std::string text(std::uint64_t count)
    {
        const std::span<const std::byte> raw = bytes(count);
        std::string out(reinterpret_cast<const char*>(raw.data()), raw.size());
        const std::size_t nul = out.find('\0');
        if (nul != std::string::npos) {
            out.resize(nul);
        }
        return out;
    }

    /** A NUL-terminated string; the NUL is consumed. */
    std::string cstring()
    {
        std::string out;
        while (m_ok && m_pos < m_data.size()) {
            const char c = static_cast<char>(m_data[m_pos++]);
            if (c == '\0') {
                return out;
            }
            out.push_back(c);
        }
        m_ok = false;
        return out;
    }

    bool signature(const char (&expected)[5])
    {
        const std::span<const std::byte> raw = bytes(4);
        return m_ok && std::memcmp(raw.data(), expected, 4) == 0;
    }

    std::uint8_t offsetSize() const
    {
        return m_offsetSize;
    }
    std::uint8_t lengthSize() const
    {
        return m_lengthSize;
    }

private:
    std::span<const std::byte> m_data;
    std::size_t m_pos = 0;
    std::uint8_t m_offsetSize = 8;
    std::uint8_t m_lengthSize = 8;
    bool m_ok = true;
};

/** Bob Jenkins' lookup3 hashlittle(), the checksum of the version 2 metadata structures. */
std::uint32_t lookup3(std::span<const std::byte> data, std::uint32_t initval = 0);

/** The number of bytes that hold @p value (at least 1), as H5VM_limit_enc_size. */
std::size_t bytes_needed(std::uint64_t value);

/** floor(log2(value)), 0 for 0. */
unsigned log2_floor(std::uint64_t value);

/** The product of @p dims, or nothing if it overflows @p limit. */
std::optional<std::uint64_t> checked_product(std::span<const std::uint64_t> dims, std::uint64_t limit = kMaxElementBytes);

struct Message
{
    std::uint16_t type = 0;
    std::uint8_t flags = 0;
    std::vector<std::byte> data;
};

struct Link
{
    std::string name;
    HDF5ObjectKind kind = HDF5ObjectKind::Unknown; // Group for a hard link until its target is read
    std::uint64_t address = kUndefinedAddress;
    std::string target; // soft and external links
    std::int64_t creationOrder = -1;
    bool hard = false;
};

struct Filter
{
    std::uint16_t id = 0;
    std::uint16_t flags = 0;
    std::vector<std::uint32_t> clientData;
};

struct StorageLayout
{
    HDF5Layout layoutClass = HDF5Layout::Contiguous;
    HDF5ChunkIndex index = HDF5ChunkIndex::None;
    int version = 3;
    std::uint64_t address = kUndefinedAddress;
    std::uint64_t size = 0;               // contiguous size
    std::vector<std::byte> compact;       // compact data
    std::vector<std::uint64_t> chunk;     // chunk dimensions (without the element size)
    std::uint8_t flags = 0;               // version 4 chunk flags
    std::uint64_t singleFilteredSize = 0; // single chunk, filtered
    std::uint32_t singleFilterMask = 0;
    std::array<std::uint8_t, 5> indexParams{}; // fixed and extensible array parameters
};

/** A chunk of a chunked dataset: where it is and how it was stored. */
struct Chunk
{
    std::vector<std::uint64_t> offset; // element offsets
    std::uint64_t address = kUndefinedAddress;
    std::uint64_t size = 0; // stored (filtered) size
    std::uint32_t filterMask = 0;
};

} // namespace hdf5_detail

//=============================================================================================================
/** The decoded object header of a group, dataset or named datatype. */
struct HDF5ObjectData
{
    std::uint64_t address = hdf5_detail::kUndefinedAddress;
    int version = 1;
    std::vector<hdf5_detail::Message> messages;

    const hdf5_detail::Message* find(std::uint16_t type) const
    {
        for (const hdf5_detail::Message& m : messages) {
            if (m.type == type) {
                return &m;
            }
        }
        return nullptr;
    }

    bool isDataset() const
    {
        return find(hdf5_detail::kLayout) != nullptr;
    }
    bool isGroup() const
    {
        return find(hdf5_detail::kSymbolTable) != nullptr || find(hdf5_detail::kLinkInfo) != nullptr || find(hdf5_detail::kLink) != nullptr || (!isDataset() && find(hdf5_detail::kDatatype) == nullptr);
    }
};

//=============================================================================================================
/** Decodes and encodes datatype and dataspace messages. */
struct HDF5DatatypeCodec
{
    static Expected<HDF5Datatype> decode(hdf5_detail::Cursor& cursor, int depth = 0);
    static Expected<HDF5Dataspace> decodeSpace(hdf5_detail::Cursor& cursor);
    static std::vector<std::byte> encode(const HDF5Datatype& type);
    static std::vector<std::byte> encodeSpace(const HDF5Dataspace& space);
};

//=============================================================================================================
/** Converts between the stored bytes of elements and HDF5Value. */
struct HDF5ValueCodec
{
    /** Decodes @p count elements of @p type from @p raw; variable-length data comes from the global heap of @p file. */
    static Expected<HDF5Value> decode(std::span<const std::byte> raw, const HDF5Datatype& type, std::vector<std::uint64_t> shape, bool isNull, HDF5FileData* file, int depth = 0);
};

//=============================================================================================================
/** The open file: its bytes, superblock and caches, shared by every handle. */
struct HDF5FileData : std::enable_shared_from_this<HDF5FileData>
{
    std::unique_ptr<ByteStream> stream;
    std::uint64_t fileSize = 0;
    std::uint64_t base = 0;
    std::uint64_t superblockOffset = 0;
    int superblockVersion = 0;
    std::uint8_t offsetSize = 8;
    std::uint8_t lengthSize = 8;
    std::uint16_t groupLeafK = 4;
    std::uint16_t groupInternalK = 16;
    std::uint16_t chunkK = 32;
    std::uint64_t rootAddress = hdf5_detail::kUndefinedAddress;
    std::map<std::uint64_t, std::shared_ptr<const HDF5ObjectData>> headers;
    std::map<std::uint64_t, std::vector<hdf5_detail::Link>> linkCache;                               // the links of each group read so far
    std::map<std::uint64_t, std::map<std::uint16_t, std::pair<std::uint64_t, std::uint64_t>>> heaps; // global heap: index -> (address, size)

    static Expected<std::shared_ptr<HDF5FileData>> open(std::unique_ptr<ByteStream> stream);

    hdf5_detail::Cursor cursor(std::span<const std::byte> data) const
    {
        return hdf5_detail::Cursor(data, offsetSize, lengthSize);
    }

    /** @return @p size bytes at @p address (relative to the base address), or a Format error if they are not all in the file. */
    Expected<std::vector<std::byte>> read(std::uint64_t address, std::uint64_t size);
    /** @return Bytes at @p address up to @p size, fewer at the end of the file (for structures whose size is read later). */
    Expected<std::vector<std::byte>> readUpTo(std::uint64_t address, std::uint64_t size);

    Expected<std::shared_ptr<const HDF5ObjectData>> object(std::uint64_t address);
    /** Name-sorted links. The append-only file cache owns the storage for the lifetime of the file. */
    Expected<std::span<const hdf5_detail::Link>> links(const HDF5ObjectData& object);
    Expected<std::vector<hdf5_detail::Link>> readLinks(const HDF5ObjectData& object);
    Expected<std::vector<HDF5Attribute>> attributes(const HDF5ObjectData& object);
    Expected<HDF5Attribute> decodeAttribute(std::span<const std::byte> message, int depth);
    Expected<HDF5Datatype> datatypeOf(const HDF5ObjectData& object, int depth = 0);
    Expected<HDF5Dataspace> dataspaceOf(const HDF5ObjectData& object);
    Expected<HDF5Datatype> sharedDatatype(std::span<const std::byte> message, int depth);
    Expected<std::vector<std::byte>> globalHeapObject(std::uint64_t collection, std::uint32_t index);
    Expected<std::string> localHeapString(std::span<const std::byte> heapData, std::uint64_t offset) const;

    Expected<hdf5_detail::StorageLayout> layoutOf(const HDF5ObjectData& object);
    Expected<std::vector<hdf5_detail::Filter>> filtersOf(const HDF5ObjectData& object);
    Expected<std::vector<hdf5_detail::Chunk>> chunks(const hdf5_detail::StorageLayout& layout, const HDF5Dataspace& space, std::size_t elementSize, bool filtered);
    Expected<std::vector<std::byte>> readElements(const HDF5ObjectData& object, const HDF5Datatype& type, const HDF5Dataspace& space, std::span<const std::uint64_t> start, std::span<const std::uint64_t> count);

    /** The heap IDs of the records of a version 2 B-tree, in key order. */
    Expected<std::vector<std::vector<std::byte>>> btree2Records(std::uint64_t address, std::uint8_t expectedType);
    /** The object of @p heapId in the fractal heap at @p heapAddress. */
    Expected<std::vector<std::byte>> fractalHeapObject(std::uint64_t heapAddress, std::span<const std::byte> heapId);

    Expected<HDF5ObjectKind> kindOf(std::uint64_t address);
    Expected<std::uint64_t> resolve(std::uint64_t groupAddress, std::string_view path, bool followLastSoft, int depth = 0);
    Expected<std::string> pathOf(std::uint64_t address);

    static HDF5Group makeGroup(std::shared_ptr<HDF5FileData> file, std::shared_ptr<const HDF5ObjectData> object, std::string path);
    static HDF5Dataset makeDataset(std::shared_ptr<HDF5FileData> file, std::shared_ptr<const HDF5ObjectData> object, std::string path, HDF5Datatype type, HDF5Dataspace space);
    static HDF5Attribute makeAttribute(std::shared_ptr<HDF5FileData> file, std::string name, HDF5Datatype type, HDF5Dataspace space, std::vector<std::byte> data);
};

} // namespace mne

#endif // IO_HDF5_FORMAT_P_H
