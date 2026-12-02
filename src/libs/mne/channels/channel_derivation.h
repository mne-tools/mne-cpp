//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channel_derivation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Linear channel derivations — bipolar montages and arbitrary weighted recombinations.
 *
 * ChannelDerivation builds an explicit derivation matrix @c D so that
 * @c derived = D · raw, where each output row is a weighted linear
 * combination of one or more input channels. Two common use cases are
 * supported directly: bipolar derivations of the form @c (anode − cathode)
 * (Fp1-F7, F7-T3, …), which are standard in clinical EEG, and arbitrary
 * sparse re-referencing schemes such as Hjorth Laplacian, double-banana,
 * or custom multi-channel sums.
 *
 * The derivation matrix is built once and then applied to every incoming
 * block; channel labels and types are updated consistently so downstream
 * processing (averaging, source localisation) sees a coherent montage.
 */

#ifndef CHANNELS_CHANNEL_DERIVATION_H
#define CHANNELS_CHANNEL_DERIVATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channels_global.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class IEEGImplantation;

//=============================================================================================================
/**
 * @brief A single derivation rule mapping input channels (with weights) to one output channel.
 *
 * @snippet ex_dsp_preprocessing/main.cpp channel_derivation_usage
 */
struct CHANNELSSHARED_EXPORT DerivationRule
{
    std::string outputName;                     ///< Name of the derived output channel.
    std::map<std::string, double> inputWeights; ///< Map of input channel name → weight.
};

//=============================================================================================================
/**
 * @brief Channel derivation and re-referencing utilities.
 *
 * Provides methods to build bipolar and common-average re-referencing schemes,
 * apply arbitrary linear derivation rules to data matrices, and read/write
 * derivation definition files.
 *
 * @snippet ex_dsp_preprocessing/main.cpp channel_derivation_usage
 */
class CHANNELSSHARED_EXPORT ChannelDerivation
{
public:
    /**
     * @brief Build bipolar derivation rules from sequential electrode pairs.
     *
     * Channels are grouped by shaft prefix (all leading alphabetic characters and
     * apostrophes before the first digit). Within each group, consecutive pairs are
     * subtracted: channel[i] − channel[i+1].
     *
     * @param[in] channelNames   List of channel names, e.g. {"LH1","LH2","LH3","RA1","RA2"}.
     *
     * @return Vector of DerivationRule, e.g. LH1-LH2 (+1·LH1, −1·LH2), LH2-LH3, RA1-RA2.
     */
    static std::vector<DerivationRule> buildBipolar(const mne::StringList& channelNames);

    /**
     * @brief Build bipolar derivation rules along the leads of an sEEG / ECoG implantation, as
     * mne.set_bipolar_reference with the pairs of neighbouring contacts.
     *
     * Each contact is paired with its next neighbour on the same lead: along a depth lead or strip,
     * and along the rows and then the columns of a grid with a known shape. The contact earlier along
     * the lead is the anode (weight +1), so a depth lead gives LA1-LA2, LA2-LA3, … Contacts more than
     * 15 mm apart are not paired: they are not neighbours on one lead.
     *
     * @param[in] implantation   Contacts and leads.
     *
     * @return Vector of DerivationRule named "anode-cathode", lead by lead.
     *
     * @since 3.0.0
     */
    static std::vector<DerivationRule> buildBipolar(const IEEGImplantation& implantation);

    /**
     * @brief Build common-average reference derivation rules.
     *
     * Each output channel equals the original channel minus the mean of all channels:
     * out_i = ch_i − (1/N) Σ ch_j.
     *
     * @param[in] channelNames   List of channel names.
     *
     * @return Vector of DerivationRule, one per input channel.
     */
    static std::vector<DerivationRule> buildCommonAverage(const mne::StringList& channelNames);

    /**
     * @brief Apply derivation rules to a data matrix.
     *
     * @param[in] matData        Input data matrix (n_channels × n_times).
     * @param[in] channelNames   Channel names corresponding to rows of matData.
     * @param[in] rules          Derivation rules to apply.
     *
     * @return A pair of (derived data matrix, derived channel names).
     *         The output matrix has n_rules rows × n_times columns.
     */
    static std::pair<Eigen::MatrixXd, mne::StringList> apply(
        const Eigen::MatrixXd& matData,
        const mne::StringList& channelNames,
        const std::vector<DerivationRule>& rules);

    /**
     * @brief Read derivation rules from an MNE-C derivation text file (the input of mne_make_derivations).
     *
     * @code
     * # comment
     * "LH1-LH2" = "LH1" - "LH2"
     * "C3-avg" = 0.75 * "C3" - 0.25 * "C4" - 0.25 * "Cz" - 0.25 * "Pz"
     * @endcode
     *
     * @param[in] path   Path to the definition file.
     *
     * Coefficients of at most 1e-6 in magnitude are dropped, and so are the derivations left without inputs, as
     * mne_make_derivations does.
     *
     * @return Vector of parsed DerivationRule. Empty on error.
     */
    static std::vector<DerivationRule> readDefinitionFile(const std::filesystem::path& path);

    /**
     * @brief Write derivation rules in MNE-C derivation text syntax, readable by readDefinitionFile and mne_make_derivations.
     *
     * @param[in] path    Path to the output file.
     * @param[in] rules   Derivation rules to write.
     *
     * @return True if the file was written successfully.
     */
    static bool writeDefinitionFile(const std::filesystem::path& path, const std::vector<DerivationRule>& rules);
};

} // namespace mne

#endif // CHANNELS_CHANNEL_DERIVATION_H
