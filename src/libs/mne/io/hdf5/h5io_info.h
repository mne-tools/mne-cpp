//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     h5io_info.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNE-Python's Info, projectors and covariances as h5io stores them (TASK 29, T29.2).
 */

#ifndef IO_HDF5_H5IO_INFO_H
#define IO_HDF5_H5IO_INFO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Covariance;
class H5ioValue;
class Info;
class Projection;

//=============================================================================================================
/**
 * Reads MNE-Python's measurement info from the dict h5io stored of it (the "info" of a TFR, a spectrum or an
 * EOG regression): sfreq, the channels with their kind, coil type, unit, calibration, location (loc, as the
 * FIFF reader converts it) and coordinate frame, bads, projectors, the device-to-head, CTF-to-head and
 * device-to-CTF transforms, the digitization points, highpass, lowpass, line_freq, meas_date, description,
 * experimenter and project. HPI measurements, CTF compensations and subject info are not read.
 *
 * @param[in] info   The h5io dict.
 *
 * @return The info, or Format if a required key (sfreq, chs) is missing or of the wrong type.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<Info> info_from_h5io(const H5ioValue& info);

/**
 * The dict MNE-Python's Info(**dict) reads back as @p info: every key of mne.create_info, with MNE-CPP's
 * channels, bads, projectors, transforms, digitization points, filter settings and measurement date.
 *
 * @param[in] info    The info.
 * @param[in] sfreq   The sampling frequency in double precision, e.g. of a TFR (Info keeps it in single
 *                    precision, as FIFF); 0 to write info.sfreq. It is written only if info.sfreq is its rounding.
 *
 * @return The h5io dict.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT H5ioValue h5io_from_info(const Info& info, double sfreq = 0.0);

/**
 * @param[in] projs   An h5io list of MNE-Python's Projection dicts (kind, active, desc, data).
 *
 * @return The projectors, or Format.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<std::vector<Projection>> projections_from_h5io(const H5ioValue& projs);

/**
 * @param[in] projs   The projectors.
 *
 * @return The h5io list MNE-Python reads as Projection dicts.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT H5ioValue h5io_from_projections(const std::vector<Projection>& projs);

/**
 * @param[in] cov   An h5io dict of MNE-Python's Covariance (data, names, bads, projs, nfree, diag, kind, method,
 *                  loglik).
 *
 * @return The covariance, or Format.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<Covariance> covariance_from_h5io(const H5ioValue& cov);

/**
 * @param[in] cov   The covariance.
 *
 * @return The h5io dict MNE-Python's read_beamformer turns back into a Covariance.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT H5ioValue h5io_from_covariance(const Covariance& cov);

} // namespace mne

#endif // IO_HDF5_H5IO_INFO_H
