//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tfr_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_tfrs(), read_spectrum(), read_csd() and their writers: time-frequency power, spectra and
 *           cross-spectral densities in MNE-Python's HDF5 format (TASK 29, T29.2).
 */

#ifndef DSP_TFR_IO_H
#define DSP_TFR_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>
#include "average_tfr.h"
#include "cross_spectral_density.h"
#include "spectrum.h"

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <span>
#include <variant>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** A time-frequency object of a file: averaged (or of continuous data) or per epoch. @since 3.0.0 */
using TFR = std::variant<AverageTFR, EpochsTFR>;

/** A spectrum of a file: of continuous or averaged data, or per epoch. @since 3.0.0 */
using SpectrumOrEpochs = std::variant<Spectrum, EpochsSpectrum>;

//=============================================================================================================
/**
 * Reads the time-frequency power MNE-Python saved (tfr.save or mne.time_frequency.write_tfrs, read by
 * mne.time_frequency.read_tfrs): an AverageTFR (one of a RawTFR without nave), or an EpochsTFR, with the info
 * of the channels, frequencies, times, method and, per epoch, events, event_id, selection and drop_log.
 *
 * @param[in] path   The -tfr.h5 file.
 *
 * @return One TFR for a file of tfr.save, one per condition for a file of write_tfrs; Unsupported for complex
 *         values and tapers (output="complex"), Format for a file that is not a TFR.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<std::vector<TFR>> read_tfrs(const std::filesystem::path& path);

/**
 * Writes @p tfr as MNE-Python's AverageTFR.save does (a RawTFR's when it has no nave), so that read_tfrs reads it
 * back.
 *
 * @param[in] path   The file (MNE-Python's name ends in -tfr.h5).
 * @param[in] tfr    The TFR; its info must be set (MNE-Python needs it).
 *
 * @return Nothing, or InvalidArgument for a TFR without info or whose power does not match its axes.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_tfr(const std::filesystem::path& path, const AverageTFR& tfr);

/**
 * @param[in] path   The file (MNE-Python's name ends in -tfr.h5).
 * @param[in] tfr    The TFR of the epochs; its info must be set.
 *
 * @return Nothing, or InvalidArgument; as MNE-Python's EpochsTFR.save.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_tfr(const std::filesystem::path& path, const EpochsTFR& tfr);

/**
 * Writes several averaged TFRs into one file as mne.time_frequency.write_tfrs does: as a list of (comment, TFR),
 * the comment the condition read_tfrs(fname, condition=...) selects (its index when empty).
 *
 * @param[in] path   The file (MNE-Python's name ends in -tfr.h5).
 * @param[in] tfrs   The TFRs; each info must be set.
 *
 * @return Nothing, or InvalidArgument.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_tfrs(const std::filesystem::path& path, std::span<const AverageTFR> tfrs);

/**
 * Reads the spectrum MNE-Python saved (spectrum.save, read by mne.time_frequency.read_spectrum): a Spectrum of
 * continuous, averaged or evoked data, or an EpochsSpectrum.
 *
 * @param[in] path   The .h5 file.
 *
 * @return The spectrum; Unsupported for complex values and tapers (output="complex"), Format for a file that
 *         is not a spectrum.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<SpectrumOrEpochs> read_spectrum(const std::filesystem::path& path);

/**
 * @param[in] path       The file (.h5).
 * @param[in] spectrum   The spectrum; its info must be set.
 *
 * @return Nothing, or InvalidArgument; as MNE-Python's Spectrum.save.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_spectrum(const std::filesystem::path& path, const Spectrum& spectrum);

/**
 * @param[in] path       The file (.h5).
 * @param[in] spectrum   The spectrum of the epochs; its info must be set.
 *
 * @return Nothing, or InvalidArgument; as MNE-Python's EpochsSpectrum.save.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_spectrum(const std::filesystem::path& path, const EpochsSpectrum& spectrum);

/**
 * Reads the cross-spectral density MNE-Python saved (csd.save, read by mne.time_frequency.read_csd; h5io title
 * "conpy"): one Hermitian matrix per frequency (or frequency bin) from the upper triangle MNE-Python stores, their
 * mean, the channel names, tmin, tmax, n_fft and the projectors.
 *
 * @param[in] path   The .h5 file.
 *
 * @return The CSD, or Format for a file that is not a CSD.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<CrossSpectralDensity> read_csd(const std::filesystem::path& path);

/**
 * Writes @p csd as MNE-Python's CrossSpectralDensity.save does (the upper triangle of each matrix).
 *
 * @param[in] path   The file (.h5).
 * @param[in] csd    The CSD; chNames must name its rows.
 *
 * @return Nothing, or InvalidArgument for a CSD whose matrices, names and frequencies do not agree.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_csd(const std::filesystem::path& path, const CrossSpectralDensity& csd);

} // namespace mne

#endif // DSP_TFR_IO_H
