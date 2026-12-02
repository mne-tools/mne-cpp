//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     asa_electrode_reader.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     September 2014
 * @brief    Reader for ANT/ASA @c .elc electrode files used by the topographic plotting widgets.
 *
 * ANT @c .elc is the ASCII electrode list of ANT/eemagine systems with 3-D head-frame
 * and 2-D projected positions and a unit declaration (mm / cm / m). MNE-C @c .lout
 * layouts are read by @ref mne::Layout.
 */

#ifndef CHANNELS_ASA_ELECTRODE_READER_H
#define CHANNELS_ASA_ELECTRODE_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channels_global.h"
#include "dig_montage.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Reads ANT/ASA .elc files, which hold the electrode positions of an EEG cap.
 *
 * @brief Reads ANT/ASA .elc electrode files.
 *
 * @snippet ex_channels/main.cpp asa_electrode_reader_usage
 */
class CHANNELSSHARED_EXPORT ASAElectrodeReader
{
public:
    //=========================================================================================================
    /**
     * Reads an .elc file, as mne.channels.read_custom_montage(head_size=None) does.
     *
     * @param[in]  path           The .elc file.
     * @param[out] positions_2d   If given, set to the 2-D positions of the Positions2D block, in the file's unit and in
     *                            the order of the electrodes; empty if the file has none.
     *
     * @return The electrodes in metres in the frame of the file, every position an EEG electrode (Nz, LPA and RPA
     *         included), or no value if the file has no .elc extension, cannot be opened or is malformed.
     */
    static std::optional<DigMontage> read_elc(const std::filesystem::path& path, std::vector<Eigen::Vector2d>* positions_2d = nullptr);

    //=========================================================================================================
    /**
     * Parses the text of an .elc file.
     *
     * Position lines are @c "name : x y z" or plain @c "x y z"; the names of a Labels block take precedence.
     * Lines starting with @c # are comments. The positions are in the unit of the UnitPosition line (m, cm or mm;
     * mm if there is none).
     *
     * @param[in]  text           The file contents.
     * @param[out] positions_2d   If given, set to the 2-D positions of the Positions2D block, in the file's unit.
     *
     * @return The electrodes in metres, or no value if there are none, the unit is unknown or names and positions
     *         do not pair up.
     */
    static std::optional<DigMontage> parse_elc(std::string_view text, std::vector<Eigen::Vector2d>* positions_2d = nullptr);
};

} // namespace mne

#endif // CHANNELS_ASA_ELECTRODE_READER_H
