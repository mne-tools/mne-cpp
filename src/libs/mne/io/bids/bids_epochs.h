//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_epochs.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_epochs_bids(): epoched recordings of a BIDS dataset, as mne_bids.read_epochs_bids.
 */

#ifndef IO_BIDS_EPOCHS_H
#define IO_BIDS_EPOCHS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include "bids_path.h"

#include <mne/base/error.h>
#include <mne/io/fiff/fiff_epochs_io.h>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Reads an epoched recording of a BIDS dataset (RecordingType "epoched"), like
 * mne_bids.read_epochs_bids(bids_path) (mne-bids 0.21): FIFF epochs (.fif) with read_epochs(), EEGLAB epochs (.set)
 * with read_epochs_eeglab(), and continuous EDF, BDF or BrainVision files cut into trials of the sidecar's
 * EpochLength, at the onsets of events.tsv (its sample, begSample or onset column; trials beyond the recording
 * dropped) or one after another without one. Then the sidecars, as mne-bids applies them: channels.tsv (the types of
 * all but MEG channels with their coil and unit, the units, the bad channels; a STI 014 channel channels.tsv does not
 * list is dropped), the line frequency of the sidecar JSON and the acquisition time of scans.tsv (meas_date, for
 * epochs with annotations).
 *
 * Not applied: electrodes.tsv and coordsystem.json (mne-bids sets a montage) and participants.tsv (subject_info,
 * which Info does not hold).
 *
 * @param[in] bidsPath   The recording (root, subject, datatype, task, suffix and extension).
 *
 * @return The epochs; NotFound if the file does not exist, InvalidArgument for a format mne-bids does not read
 *         epochs of, a sidecar without EpochLength, or channels.tsv naming other channels than the data; else the
 *         error of the reader.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<EpochsFile> read_epochs_bids(const BIDSPath& bidsPath);

} // namespace mne

#endif // IO_BIDS_EPOCHS_H
