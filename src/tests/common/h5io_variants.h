//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     h5io_variants.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Changed copies of MNE-Python's h5io files, for the tests of the readers that must refuse them.
 */

#ifndef TESTS_COMMON_H5IO_VARIANTS_H
#define TESTS_COMMON_H5IO_VARIANTS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/hdf5/h5io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace mne::test
{

//=============================================================================================================
/**
 * @param[in] dict  An h5io dict.
 * @param[in] key   A key.
 *
 * @return The dict without that key.
 */
inline H5ioValue h5io_without(const H5ioValue& dict, std::string_view key)
{
    H5ioValue out = H5ioValue::dict();
    for (const auto& [name, value] : dict.items()) {
        if (name != key) {
            out.insert(name, value);
        }
    }
    return out;
}

//=============================================================================================================
/**
 * Reads an h5io file, changes what it holds and writes it under the same title, as h5io would have written the
 * changed object.
 *
 * @param[in] source    The h5io file (written by MNE-Python).
 * @param[in] title     Its h5io title ("mnepython", "conpy", "h5io").
 * @param[in] target    Where to write the changed copy.
 * @param[in] change    What to change.
 *
 * @return @p target, or an empty path if the source cannot be read or the copy not written.
 */
inline std::filesystem::path h5io_variant(const std::filesystem::path& source, std::string_view title, const std::filesystem::path& target, const std::function<void(H5ioValue&)>& change)
{
    auto value = read_h5io(source, title);
    if (!value) {
        return {};
    }
    change(*value);
    return write_h5io(target, *value, title) ? target : std::filesystem::path();
}

} // namespace mne::test

#endif // TESTS_COMMON_H5IO_VARIANTS_H
