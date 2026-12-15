//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_file.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HDF5File, HDF5Group, HDF5Dataset and HDF5Attribute: reading HDF5 files without libhdf5 (TASK 29, D66).
 */

#ifndef IO_HDF5_FILE_H
#define IO_HDF5_FILE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_datatype.h"
#include "hdf5_value.h"

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

struct HDF5FileData;
struct HDF5ObjectData;

/** What a link of a group points to. @since 3.0.0 */
enum class HDF5ObjectKind : std::uint8_t
{
    Group,         /**< A group. */
    Dataset,       /**< A dataset. */
    NamedDatatype, /**< A committed datatype. */
    SoftLink,      /**< A soft link (a path) that does not resolve. */
    ExternalLink,  /**< A link into another file (not followed). */
    Unknown        /**< An object header of another kind. */
};

/** How a dataset stores its elements. @since 3.0.0 */
enum class HDF5Layout : std::uint8_t
{
    Compact,    /**< In the object header. */
    Contiguous, /**< In one block of the file. */
    Chunked,    /**< In chunks of equal shape, found through a chunk index, each through a filter pipeline. */
    Virtual     /**< Mapped from other datasets (not read). */
};

/** How a chunked dataset finds its chunks (HDF5 File Format Specification 3.0, IV.A.2.i). @since 3.0.0 */
enum class HDF5ChunkIndex : std::uint8_t
{
    None,            /**< Not chunked. */
    BTreeV1,         /**< A version 1 B-tree (layout message versions 1 to 3, libver earliest). */
    SingleChunk,     /**< One chunk of the dataset's size. */
    Implicit,        /**< Chunks at computed addresses. */
    FixedArray,      /**< A fixed array (fixed maximum dimensions). */
    ExtensibleArray, /**< An extensible array (one unlimited dimension). */
    BTreeV2          /**< A version 2 B-tree (several unlimited dimensions). */
};

/** The filters of a chunk's pipeline, with their HDF5 identifiers. @since 3.0.0 */
enum class HDF5Filter : std::uint16_t
{
    Deflate = 1,    /**< zlib (h5py's "gzip"). */
    Shuffle = 2,    /**< Byte shuffle. */
    Fletcher32 = 3, /**< Fletcher-32 checksum. */
    Szip = 4,       /**< SZIP (not read). */
    NBit = 5,       /**< N-bit (not read). */
    ScaleOffset = 6 /**< Scale-offset (read). */
};

class HDF5Group;
class HDF5Dataset;

//=============================================================================================================
/**
 * An attribute of a group or dataset: its name, datatype, dataspace and value.
 *
 * @brief An HDF5 attribute.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Attribute
{
public:
    const std::string& name() const;        /**< @return The name. */
    const HDF5Datatype& datatype() const;   /**< @return The datatype. */
    const HDF5Dataspace& dataspace() const; /**< @return The dataspace. */
    Expected<HDF5Value> read() const;       /**< @return The value. */

private:
    friend struct HDF5FileData;
    std::shared_ptr<HDF5FileData> m_file;
    std::string m_name;
    HDF5Datatype m_type;
    HDF5Dataspace m_space;
    std::vector<std::byte> m_data;
};

//=============================================================================================================
/**
 * What groups and datasets have in common: an object header at an address, with attributes.
 *
 * @brief An object of an HDF5 file.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Object
{
public:
    std::uint64_t address() const;   /**< @return The address of the object header, its identity in the file. */
    const std::string& path() const; /**< @return The path the object was opened by. */

    Expected<std::vector<std::string>> attributeNames() const; /**< @return The attribute names, sorted. */
    /** @param[in] name   An attribute name. @return Whether there is an attribute @p name. */
    bool hasAttribute(std::string_view name) const;
    /** @param[in] name   An attribute name. @return The attribute @p name. */
    Expected<HDF5Attribute> attribute(std::string_view name) const;
    /** @param[in] name   An attribute name. @return The value of attribute @p name. */
    Expected<HDF5Value> readAttribute(std::string_view name) const;

protected:
    friend struct HDF5FileData;
    std::shared_ptr<HDF5FileData> m_file;
    std::shared_ptr<const HDF5ObjectData> m_object;
    std::string m_path;
};

//=============================================================================================================
/**
 * A group: named links to groups and datasets. Paths are relative to the group ("a/b"), or absolute ("/a/b").
 *
 * @brief An HDF5 group.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Group : public HDF5Object
{
public:
    /** @return The link names, sorted by their bytes as h5py iterates them. */
    Expected<std::vector<std::string>> linkNames() const;
    /** @return The link names in creation order where the group tracks it, else sorted. */
    Expected<std::vector<std::string>> linkNamesInCreationOrder() const;
    /** @param[in] path   A path. @return What the path points to. */
    Expected<HDF5ObjectKind> kindOf(std::string_view path) const;
    /** @param[in] path   A path. @return Whether the path points to a group or dataset. */
    bool contains(std::string_view path) const;
    /** @param[in] path   A path. @return The group there. */
    Expected<HDF5Group> group(std::string_view path) const;
    /** @param[in] path   A path. @return The dataset there. */
    Expected<HDF5Dataset> dataset(std::string_view path) const;
    /** @param[in] name   A link of this group. @return The target path of a soft link. */
    Expected<std::string> softLinkTarget(std::string_view name) const;
};

//=============================================================================================================
/**
 * A dataset: an n-dimensional array of a datatype, stored compact, contiguous or in chunks.
 *
 * @brief An HDF5 dataset.
 *
 * @snippet ex_decoding/main.cpp hdf5_inspect
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Dataset : public HDF5Object
{
public:
    const HDF5Datatype& datatype() const;          /**< @return The element type. */
    const HDF5Dataspace& dataspace() const;        /**< @return The shape. */
    HDF5Layout layout() const;                     /**< @return How the elements are stored. */
    HDF5ChunkIndex chunkIndex() const;             /**< @return How chunks are found. */
    std::vector<std::uint64_t> chunkShape() const; /**< @return The chunk shape (empty if not chunked). */
    std::vector<HDF5Filter> filters() const;       /**< @return The filter pipeline, in the order applied on writing. */

    /** @return All elements. */
    Expected<HDF5Value> read() const;

    /**
     * Reads a block of elements (a hyperslab with stride 1) without reading the rest of a contiguous dataset or the
     * chunks outside the block.
     *
     * @param[in] start   The first index in each dimension.
     * @param[in] count   The number of elements in each dimension.
     *
     * @return The block, of shape @p count.
     */
    Expected<HDF5Value> read(std::span<const std::uint64_t> start, std::span<const std::uint64_t> count) const;

private:
    friend struct HDF5FileData;
    HDF5Datatype m_type;
    HDF5Dataspace m_space;
};

//=============================================================================================================
/**
 * An HDF5 file opened for reading, as the HDF5 File Format Specification 3.0 describes it: superblock versions 0 to
 * 3, object headers versions 1 and 2, groups by symbol table or link messages (compact and dense), attributes
 * (compact and dense), every datatype h5py and h5io write, compact, contiguous and chunked layouts with every chunk
 * index and the deflate, shuffle, Fletcher-32 and scale-offset filters. Every offset, size and count read from the file is checked
 * against the file and against limits, so a damaged or hostile file gives an Error, never a crash.
 *
 * The handles (groups, datasets, attributes) share the file; one file and its handles belong to one thread.
 *
 * @brief An HDF5 file, read without libhdf5.
 *
 * @snippet ex_decoding/main.cpp hdf5_inspect
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5File
{
public:
    /** @param[in] path   The file. @return The file, or an Io or Format error. */
    static Expected<HDF5File> open(const std::filesystem::path& path);
    /** @param[in] bytes   The file in memory. @return The file, or a Format error. */
    static Expected<HDF5File> fromBytes(std::vector<std::byte> bytes);

    int superblockVersion() const;          /**< @return The superblock version, 0 to 3. */
    std::uint64_t superblockOffset() const; /**< @return Where the superblock is (after a user block). */
    HDF5Group root() const;                 /**< @return The root group. */

    /** @param[in] address   An object header address, e.g. of a reference. @return The path of the object there. */
    Expected<std::string> pathOf(std::uint64_t address) const;

private:
    std::shared_ptr<HDF5FileData> m_data;
};

} // namespace mne

#endif // IO_HDF5_FILE_H
