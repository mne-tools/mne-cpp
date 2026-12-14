//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dig_montage.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Digitizer points with the names of their EEG electrodes, as mne.channels.DigMontage, and the
 *           digitizer file readers of mne.channels.
 */

#ifndef CHANNELS_DIG_MONTAGE_H
#define CHANNELS_DIG_MONTAGE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channels_global.h"
#include <mne/core/dig_point_set.h>
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Digitizer points with the names of their EEG electrodes, like mne.channels.DigMontage.
 *
 * The points come in the order of mne.channels.make_dig_montage: the cardinal points (LPA, nasion,
 * RPA), HPI coils, head shape points, then the EEG electrodes. Electrodes are numbered by the last
 * three characters of their names when all of those are numbers, and 1..n otherwise; a repeated
 * name keeps its first place and its last position. All points are in digitizer coordinates
 * (FIFFV_COORD_UNKNOWN) and in metres.
 *
 * @snippet ex_core_api/main.cpp fiff_dig_montage_usage
 */
struct DigMontage
{
    DigPointSet dig;                   /**< The digitizer points. */
    std::vector<std::string> ch_names; /**< Names of the EEG electrodes, in the order of their points. */
};

//=============================================================================================================
/**
 * Makes a montage of named EEG electrodes, as mne.channels.make_dig_montage(ch_pos=..., nasion=..., lpa=...,
 * rpa=..., coord_frame="unknown") does.
 *
 * @param[in] ch_names   Electrode names.
 * @param[in] ch_pos     Electrode positions in metres, one per name; positions without a name are left out.
 * @param[in] nasion     Nasion, or none.
 * @param[in] lpa        Left preauricular point, or none.
 * @param[in] rpa        Right preauricular point, or none.
 *
 * @return The montage: the cardinal points given, then the electrodes; a repeated name keeps its first
 *         place and its last position.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT DigMontage make_dig_montage(std::span<const std::string> ch_names,
                                                                std::span<const Eigen::Vector3d> ch_pos,
                                                                const std::optional<Eigen::Vector3d>& nasion = std::nullopt,
                                                                const std::optional<Eigen::Vector3d>& lpa = std::nullopt,
                                                                const std::optional<Eigen::Vector3d>& rpa = std::nullopt);

//=============================================================================================================
/**
 * The positions of the EEG electrodes of a montage, as the "ch_pos" of mne.channels.DigMontage.get_positions().
 *
 * @param[in] montage   The montage.
 *
 * @return One position in metres per name of @c montage.ch_names, in that order.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT std::vector<Eigen::Vector3d> electrode_positions(const DigMontage& montage);

//=============================================================================================================
/**
 * Makes a standard EEG montage of MNE-Python's positions, as mne.channels.make_standard_montage does.
 *
 * The positions are those of mne.channels.make_standard_montage("colin27_1005") and ("colin27_1020") (named
 * standard_1005 and standard_1020 before MNE-Python 1.13), in metres
 * in the MNI (fsaverage MRI) frame, with the fiducials of fsaverage (mne.coreg.get_mni_fiducials) as the cardinal
 * points, as MNE-Python takes them instead of the Nz, LPA and RPA of its tables: "colin27_1005" and
 * "colin27_1020" (94 electrodes, the 10-10 positions with the 10-20 names T3, T5, T4, T6, M1, M2, A1, A2 and
 * O9, O10) hold every other electrode of MNE-Python's table in its order. "colin27_1010" (73 positions of
 * colin27_1005, Nz included as an electrode), which MNE-Python does not have, holds the electrodes of the 10-10
 * system in its order.
 *
 * @param[in] kind   "colin27_1020", "colin27_1010" or "colin27_1005".
 *
 * @return The montage, or NotFound for an unknown kind.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT mne::Expected<DigMontage> make_standard_montage(std::string_view kind);

//=============================================================================================================
/**
 * Reads a Polhemus Isotrak file, as mne.channels.read_dig_polhemus_isotrak does.
 *
 * The three fiducials become the cardinal points. The remaining points become HPI coils for an
 * .elp file and head shape points for .hsp/.eeg files, or EEG electrodes when @p ch_names names them.
 *
 * @param[in] path       The .elp, .hsp or .eeg file.
 * @param[in] ch_names   Electrode names, one per non-fiducial point, or none.
 * @param[in] unit       Unit of the file: "m", "cm" or "mm".
 *
 * @return The montage, or why the file cannot be read: Io if it cannot be opened, Format if the
 *         extension, unit or content is wrong or the number of names does not match the points.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT mne::Expected<DigMontage> read_dig_polhemus_isotrak(const std::filesystem::path& path,
                                                                                        std::span<const std::string> ch_names = {},
                                                                                        std::string_view unit = "m");

//=============================================================================================================
/**
 * Reads the points of a Polhemus FastSCAN .txt file, as mne.channels.read_polhemus_fastscan does.
 *
 * @param[in] path             The .txt file.
 * @param[in] unit             Unit of the file: "m", "cm" or "mm".
 * @param[in] require_header   Reject files whose "%" header does not name FastSCAN.
 *
 * @return The points in metres, one per row, or why the file cannot be read: Io if it cannot be
 *         opened, Format if the extension, unit or header is wrong or a row is not three numbers.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT mne::Expected<Eigen::MatrixX3d> read_polhemus_fastscan(const std::filesystem::path& path,
                                                                                           std::string_view unit = "mm",
                                                                                           bool require_header = true);

//=============================================================================================================
/**
 * Reads a BrainVision CapTrak .bvct file, as mne.channels.read_dig_captrak does: the electrodes
 * named Nasion, LPA and RPA are the cardinal points, every other one an EEG electrode.
 *
 * @param[in] path   The .bvct file.
 *
 * @return The montage, or why the file cannot be read: Io if it cannot be opened, Format if it
 *         cannot be parsed, an electrode has no position or a fiducial is missing.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT mne::Expected<DigMontage> read_dig_captrak(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads the coordinates.xml of an EGI MFF recording, as mne.channels.read_dig_egi does.
 *
 * Sensors of type 0 become EEG electrodes named "EEG <number>", the reference (type 1) is numbered
 * after the electrodes before it, and the nasion and periauricular points (type 2) become the
 * cardinal points. Unlike mne.channels.read_dig_egi, which keeps the file's centimetres as if they
 * were metres, the positions are converted to metres (as mne.io.read_raw_egi does).
 *
 * @param[in] path   The coordinates.xml file.
 *
 * @return The montage, or why the file cannot be read: Io if it cannot be opened, Format if it
 *         cannot be parsed, a sensor has no number or position or a fiducial is missing.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT mne::Expected<DigMontage> read_dig_egi(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads a Localite .csv file ("#,name,x,y,z" in millimetres after a header row), as
 * mne.channels.read_dig_localite does.
 *
 * @param[in] path     The .csv file.
 * @param[in] nasion   Name of the point that is the nasion, or empty.
 * @param[in] lpa      Name of the point that is the left preauricular point, or empty.
 * @param[in] rpa      Name of the point that is the right preauricular point, or empty.
 *
 * @return The montage, or why the file cannot be read: Io if it cannot be opened, Format if a row
 *         is malformed, NotFound if a named fiducial is missing.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT mne::Expected<DigMontage> read_dig_localite(const std::filesystem::path& path,
                                                                                std::string_view nasion = {},
                                                                                std::string_view lpa = {},
                                                                                std::string_view rpa = {});

//=============================================================================================================
/**
 * Reads a Neuroscan .dat electrode file ("name number x y z" per line), as mne.channels.read_dig_dat
 * does: point numbers 78, 76 and 82 are the nasion, LPA and RPA, 67 (the centroid) is skipped, and
 * the coordinates are kept as they are.
 *
 * @param[in] path   The .dat file.
 *
 * @return The montage, or why the file cannot be read: Io if it cannot be opened, Format if a line
 *         does not hold five entries.
 *
 * @since 3.0.0
 */
[[nodiscard]] CHANNELSSHARED_EXPORT mne::Expected<DigMontage> read_dig_dat(const std::filesystem::path& path);

} // namespace mne

#endif // CHANNELS_DIG_MONTAGE_H
