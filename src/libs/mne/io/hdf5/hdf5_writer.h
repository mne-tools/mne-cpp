//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HDF5Writer: writing the HDF5 files h5py reads, without libhdf5 (TASK 29, D66).
 */

#ifndef IO_HDF5_WRITER_H
#define IO_HDF5_WRITER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_value.h"

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * How a dataset is stored. Without chunks and filters it is contiguous; deflate or shuffle make it chunked, in one
 * chunk of the dataset's shape unless @ref chunk_shape is given (as h5py's create_dataset(chunks=...)).
 *
 * @brief Storage options of a dataset the writer creates.
 *
 * @since 3.0.0
 */
struct IOSHARED_EXPORT HDF5DatasetOptions
{
    std::vector<std::uint64_t> chunk_shape; /**< The chunk shape (empty: contiguous, or one chunk with filters). */
    int deflate_level = -1;                 /**< zlib level 0 to 9 (h5py's compression="gzip"); -1: no deflate. */
    bool shuffle = false;                   /**< Shuffle the bytes of the elements before deflate. */
};

//=============================================================================================================
/**
 * A dataset the writer creates: its value, storage options and attributes.
 *
 * @brief A dataset of an HDF5 file being written.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5WriteDataset
{
public:
    /** @param[in] name   The attribute name. @param[in] value   Its value (a scalar or array). */
    void setAttribute(std::string_view name, HDF5Value value);

    const HDF5Value& value() const;                                           /**< @return The value. */
    const HDF5DatasetOptions& options() const;                                /**< @return The storage options. */
    const std::vector<std::pair<std::string, HDF5Value>>& attributes() const; /**< @return The attributes, in order. */

private:
    friend class HDF5WriteGroup;
    HDF5Value m_value;
    HDF5DatasetOptions m_options;
    std::vector<std::pair<std::string, HDF5Value>> m_attributes;
};

//=============================================================================================================
/**
 * A group the writer creates: its groups, datasets and attributes. Names are checked when the file is written:
 * they must be non-empty, without "/", and unique in their group.
 *
 * @brief A group of an HDF5 file being written.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5WriteGroup
{
public:
    HDF5WriteGroup();
    ~HDF5WriteGroup();
    HDF5WriteGroup(HDF5WriteGroup&&) noexcept;
    HDF5WriteGroup& operator=(HDF5WriteGroup&&) noexcept;

    /** @param[in] name   The link name. @return The new group, owned by this one. */
    HDF5WriteGroup& createGroup(std::string_view name);
    /**
     * @param[in] name      The link name.
     * @param[in] value     The elements, with their datatype and shape.
     * @param[in] options   How to store them.
     *
     * @return The new dataset, owned by this group.
     */
    HDF5WriteDataset& createDataset(std::string_view name, HDF5Value value, HDF5DatasetOptions options = {});
    /** @param[in] name   The attribute name. @param[in] value   Its value. */
    void setAttribute(std::string_view name, HDF5Value value);

    const std::vector<std::pair<std::string, std::unique_ptr<HDF5WriteGroup>>>& groups() const;     /**< @return The groups. */
    const std::vector<std::pair<std::string, std::unique_ptr<HDF5WriteDataset>>>& datasets() const; /**< @return The datasets. */
    const std::vector<std::pair<std::string, HDF5Value>>& attributes() const;                       /**< @return The attributes. */

private:
    std::vector<std::pair<std::string, std::unique_ptr<HDF5WriteGroup>>> m_groups;
    std::vector<std::pair<std::string, std::unique_ptr<HDF5WriteDataset>>> m_datasets;
    std::vector<std::pair<std::string, HDF5Value>> m_attributes;
};

//=============================================================================================================
/**
 * Writes an HDF5 file of the subset h5py reads and h5py writes by default (libver earliest): superblock version 0,
 * version 1 object headers, groups as symbol tables (version 1 B-trees, local heaps), attributes in the object
 * header (up to 64 KiB each), contiguous and chunked datasets (a version 1 B-tree of chunks, deflate and shuffle),
 * variable-length strings in the global heap, scalar, simple and null dataspaces. The values can be fixed-point and
 * floating-point numbers (4 and 8 bytes), h5py's complex numbers and bools, enums, fixed-length and variable-length
 * strings and opaque values. The same tree always gives the same bytes.
 *
 * @brief Writes HDF5 files without libhdf5.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Writer
{
public:
    /** @return The root group to fill. */
    HDF5WriteGroup& root();

    /** @return The file; an InvalidArgument error for a bad name or value, Unsupported for a value it cannot store. */
    Expected<std::vector<std::byte>> toBytes() const;

    /** @param[in] path   Where to write (an existing file is replaced). @return Nothing, or the error. */
    Expected<void> write(const std::filesystem::path& path) const;

private:
    HDF5WriteGroup m_root;
};

} // namespace mne

#endif // IO_HDF5_WRITER_H
