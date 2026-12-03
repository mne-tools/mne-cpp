//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fit_projections.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     January 2017
 * @brief    The SSP projection items of a dipole fit, read as MNE-C did.
 *
 * The dipole fit (MNE-C @c dipole_fit_setup.c) reads the SSP vectors of its projection files and
 * adds an average EEG reference when the fit uses EEG; @ref mne::Projection::make_projector makes
 * the projector, which is applied like the @c proj of @ref mne::Raw and @ref mne::Evoked.
 */

#ifndef INV_FIT_PROJECTIONS_H
#define INV_FIT_PROJECTIONS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_global.h>
#include <mne/base/error.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_info.h>
#include <mne/core/projection.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

//=============================================================================================================
/**
 * Reads the SSP vectors of the projection files of a dipole fit and switches them on; when the
 * channels include EEG and no file holds an average EEG reference, it is added (MNE-C
 * @c make_projection).
 *
 * @param[in] files   FIFF files holding projection items.
 * @param[in] chs     The channels to fit.
 *
 * @return The projection items, none if they would not affect @p chs, or why a file cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] INVSHARED_EXPORT mne::Expected<std::vector<mne::Projection>> read_fit_projections(const std::vector<std::filesystem::path>& files,
                                                                                                std::span<const mne::ChannelInfo> chs);

//=============================================================================================================
/**
 * The average EEG reference over the EEG channels, with MNE-C's single-precision weight
 * 1/sqrt(n) (MNE-C @c mne_proj_op_average_eeg_ref).
 *
 * @param[in] chs   The channels.
 *
 * @return The projection item, or nullopt if there is no EEG channel.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT std::optional<mne::Projection> average_eeg_reference(std::span<const mne::ChannelInfo> chs);

//=============================================================================================================
/**
 * A summary of projection items, one line per item, optionally with the vectors (MNE-C
 * @c mne_proj_op_report_data).
 *
 * @param[in] projs       The projection items.
 * @param[in] tag         Prefix of every line.
 * @param[in] list_data   Also list the vectors.
 * @param[in] exclude     Channels shown as zero in the listed vectors.
 *
 * @return The summary, or "Empty operator" without items.
 *
 * @since 3.0.0
 */
INVSHARED_EXPORT std::string report_projections(const std::vector<mne::Projection>& projs,
                                                const std::string& tag,
                                                bool list_data = false,
                                                const StringList& exclude = {});

} // namespace mne::detail

#endif // INV_FIT_PROJECTIONS_H
