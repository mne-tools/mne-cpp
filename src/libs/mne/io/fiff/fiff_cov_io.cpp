//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_cov_io.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing covariance matrices in FIFF files: read_cov() and write_cov().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_cov_io.h"

#include "fiff_dir_node.h"
#include "fiff_constants.h"
#include "fiff_stream.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::ErrorCode;
using mne::fail;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Covariance> mne::read_cov(const std::filesystem::path& path)
{
    auto stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    Covariance cov;
    if (!stream->read_cov(stream->dirtree(), FIFFV_MNE_NOISE_COV, cov)) {
        return fail(ErrorCode::NotFound, "No noise covariance in {}", mne::utf8_from_path(path));
    }
    return cov;
}

//=============================================================================================================

mne::Expected<void> mne::write_cov(const std::filesystem::path& path, const Covariance& cov)
{
    auto pStream = path.empty() ? nullptr : FIFFStream::start_file(path);
    if (!pStream) {
        return fail(ErrorCode::Io, "Cannot write the covariance to '{}'", mne::utf8_from_path(path));
    }

    pStream->start_block(FIFFB_MEAS);
    pStream->write_id(FIFF_BLOCK_ID);
    pStream->write_cov(cov);
    pStream->end_block(FIFFB_MEAS);
    pStream->end_file();
    pStream->close();

    return {};
}
