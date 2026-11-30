//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     inv_deriv_set.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Set of channel derivations (montages): MNE-C derivation files, text definitions and matching to recordings.
 *
 * @ref mne::InvDerivSet is the C++ counterpart of MNE-C's @c mneDerivSet
 * (@c mne_derivations.c, @c mne_make_derivations). A derivation defines a
 * virtual channel as a weighted sum of recorded channels, e.g. a bipolar
 * pair or an average reference. Sets are read and written as
 * @c FIFFB_MNE_DERIVATIONS blocks and from MNE-C's text syntax, and are
 * matched to the channels of a recording before raw data are read through them.
 */

#ifndef INV_DERIV_SET_H
#define INV_DERIV_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"
#include "inv_deriv.h"
#include <mne/core/channel_info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <memory>
#include <optional>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Collection of channel derivations.
 *
 * @snippet ex_mne_api/main.cpp mne_deriv_set_usage
 */
class INVSHARED_EXPORT InvDerivSet
{
public:
    /** Derived channel name and the weight of every input channel. */
    using Definition = std::pair<std::string, std::map<std::string, double>>;

    InvDerivSet() = default;
    InvDerivSet(InvDerivSet&&) = default;
    InvDerivSet& operator=(InvDerivSet&&) = default;
    ~InvDerivSet() = default;

    //=========================================================================================================
    /**
     * Copies the set including every derivation.
     *
     * @param[in] other   The set to copy.
     */
    InvDerivSet(const InvDerivSet& other)
    {
        append(other);
    }

    //=========================================================================================================
    /**
     * Replaces the derivations by copies of those of another set.
     *
     * @param[in] other   The set to copy.
     *
     * @return This set.
     */
    InvDerivSet& operator=(const InvDerivSet& other)
    {
        if (this != &other) {
            derivs.clear();
            append(other);
        }
        return *this;
    }

    //=========================================================================================================
    /**
     * Reads every derivation stored in the @c FIFFB_MNE_DERIVATIONS blocks of a file (MNE-C @c mne_read_deriv).
     *
     * @param[in] path   A derivation file written by write() or MNE-C @c mne_make_derivations.
     *
     * @return The set (empty if the file holds no derivations), or no value if the file cannot be read.
     */
    static std::optional<InvDerivSet> read(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Reads MNE-C's text syntax (@c mne_make_derivations --in).
     *
     * Each derivation is @c name = followed by terms joined by + and -; a term is a
     * channel name optionally preceded by a weight and *, e.g.
     * @c "EEG 001-EEG 002" = "EEG 001" - "EEG 002". Names with spaces are quoted,
     * tokens are separated by white space and @c # starts a comment line. Weights of
     * the same input channel add up; derivations whose weights are all zero are dropped.
     *
     * @param[in] path   The text file.
     *
     * @return One derivation holding all definitions, or no value on a syntax error.
     */
    static std::optional<InvDerivSet> readText(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Builds one derivation from definitions such as those of dsp::ChannelDerivation.
     *
     * @param[in] definitions   Derived channel names with the weights of their inputs.
     * @param[in] name          Short name of the derivation.
     *
     * @return A set with one derivation; input channels appear in order of first use.
     */
    static InvDerivSet fromDefinitions(const std::vector<Definition>& definitions, const std::string& name = {});

    //=========================================================================================================
    /**
     * Writes the set as a @c FIFFB_MNE_DERIVATIONS block (MNE-C @c mne_write_deriv_file).
     *
     * @param[in] path   The output file.
     *
     * @return True if the file was written; an empty set is not written.
     */
    bool write(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Returns every derivation of the set as definitions, in file order.
     *
     * @return Derived channel names with the weights of their inputs.
     */
    std::vector<Definition> definitions() const;

    //=========================================================================================================
    /**
     * Appends copies of the derivations of another set (MNE-C @c mne_merge_deriv_sets).
     *
     * @param[in] other   The derivations to append.
     */
    void append(const InvDerivSet& other);

    //=========================================================================================================
    /**
     * Keeps the derivations whose inputs are all among @p chNames and merges them into one
     * derivation whose columns are exactly @p chNames (MNE-C @c mne_match_merge_deriv).
     *
     * @param[in] chNames   Channel names of a recording, in data order.
     *
     * @return The merged derivation with InvDeriv::in_use set, or nullptr if nothing matched.
     */
    std::unique_ptr<InvDeriv> match(const StringList& chNames) const;

    //=========================================================================================================
    /**
     * Returns the number of derived channels over all derivations (MNE-C @c mne_count_deriv).
     *
     * @return The total number of rows.
     */
    int count() const;

    std::vector<std::unique_ptr<InvDeriv>> derivs; /**< The derivations, owned. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // INV_DERIV_SET_H
