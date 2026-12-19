//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_tag_values_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: the checked values of FIFF tags, for the readers of mne_io - a damaged file is an error of its
 *           reader, never a dereferenced nullptr.
 */

#ifndef IO_FIFF_TAG_VALUES_P_H
#define IO_FIFF_TAG_VALUES_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_tag.h"
#include <mne/io/io_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <optional>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @param[in] tag   A tag as FIFFStream::read_tag() returns it.
 *
 * @return Its first integer; nothing for a missing tag, one of another type than FIFFT_INT or one too short.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT std::optional<std::int32_t> fiff_int_of(const std::optional<FIFFTag>& tag);

//=============================================================================================================
/**
 * @param[in] tag   A tag as FIFFStream::read_tag() returns it.
 *
 * @return Its first float; nothing for a missing tag, one of another type than FIFFT_FLOAT or one too short.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT std::optional<float> fiff_float_of(const std::optional<FIFFTag>& tag);

} // namespace mne

#endif // IO_FIFF_TAG_VALUES_P_H
