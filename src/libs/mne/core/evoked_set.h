//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     evoked_set.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Florian Schlembach <fschlembach@web.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     July 2012
 * @brief    Set of averaged evoked responses sharing an Info, with batch averaging driven by an ave-style description.
 *
 * A single ``*-ave.fif`` typically contains several @c FIFFB_EVOKED
 * blocks (one per stimulus condition / averaging category). @ref
 * mne::EvokedSet groups them: a shared @ref mne::Info and a list of
 * @ref mne::Evoked instances, plus channel-picking and compensation
 * helpers that apply uniformly to the whole set.
 *
 * The batch averaging of computeAverages() is driven by the descriptor
 * structs of @c average_description.h. read_evokeds() and write_evokeds()
 * in @c fiff_evoked_io.h read and write a set as a FIFF file.
 */

#ifndef CORE_EVOKED_SET_H
#define CORE_EVOKED_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include "evoked.h"
#include "info.h"
#include <mne/math/math_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <string>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Raw;
struct AverageDescription;
struct RejectionParams;

//=============================================================================================================
/**
 * @brief Set of @ref Evoked instances sharing one @ref Info, plus channel-picking and compensation helpers.
 *
 * The on-disk shape of a ``*-ave.fif``: one @ref Info and one
 * @ref Evoked per @c FIFFB_EVOKED block (one per averaging
 * condition). Conversion utilities pick channels and shift compensation
 * state across the whole set in lock-step.
 *
 * @snippet ex_core_api/main.cpp fiff_evoked_set_usage
 */
class CORESHARED_EXPORT EvokedSet
{
public:
    //=========================================================================================================
    /**
     * Constructs a evoked data set.
     */
    EvokedSet();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_EvokedSet    Evoked data set which should be copied.
     */
    EvokedSet(const EvokedSet& p_EvokedSet);

    //=========================================================================================================
    /**
     * Copy assignment. Every member has value semantics, so the
     * compiler-generated member-wise assignment is correct. It is declared
     * explicitly because declaring a copy constructor and/or a destructor
     * deprecates the implicitly generated one.
     *
     * @param[in] other   Object to assign from.
     *
     * @return reference to this object.
     */
    EvokedSet& operator=(const EvokedSet& other) = default;

    //=========================================================================================================
    /**
     * Destroys the evoked data set.
     */
    ~EvokedSet();

    //=========================================================================================================
    /**
     * Initializes evoked data set.
     */
    void clear();

    //=========================================================================================================
    /**
     * fiff_pick_channels_evoked
     *
     * Pick desired channels from evoked-response data
     *
     * @param[in] include   - Channels to include (if empty, include all available).
     * @param[in] exclude   - Channels to exclude (if empty, do not exclude any).
     *
     * @return the desired evoked data set.
     */
    EvokedSet pick_channels(const StringList& include = {},
                            const StringList& exclude = {}) const;

    //=========================================================================================================
    /**
     * mne_compensate_to
     *
     * Changes the CTF gradient compensation grade of all evoked responses in place.
     *
     * @param[in] to    Desired compensation grade.
     *
     * @return true if the data were changed, false if they already had that grade or it is not available.
     */
    bool compensate_to(std::int32_t to);

    //=========================================================================================================
    /**
     * fiff_find_evoked
     *
     * Find evoked data sets
     *
     * @param[out] p_EvokedSet   The read evoked data set.
     *
     * @return true when any set was found, false otherwise.
     */
    bool find_evoked(const EvokedSet& p_EvokedSet) const;

    //=========================================================================================================
    /**
     * Compute a grand average across multiple evoked data sets (mne.grand_average with
     * interpolate_bads=False, drop_bads=True).
     * For each category, channels marked bad in any set are dropped, the common channels
     * are kept and the sets are combined with equal weights. nave is set to the number
     * of sets and the comment to "Grand average (n = N)".
     *
     * @param[in] evokedSets    List of evoked data sets to combine.
     * @return The grand-average evoked set, or an empty set if input is empty.
     */
    static EvokedSet computeGrandAverage(const std::vector<EvokedSet>& evokedSets);

    //=========================================================================================================
    /**
     * Compute epoch-based averages from raw data according to an averaging description.
     *
     * For each category in the description, matching events are epoched from the raw data,
     * artifact-rejected, baseline-corrected, and averaged into an Evoked entry.
     *
     * @param[in] raw           The raw data.
     * @param[in] desc          The averaging description (categories, rejection, etc.).
     * @param[in] events        Event matrix (nEvents x 3): [sample, from, to].
     * @param[out] log          Processing log output.
     * @return EvokedSet containing one Evoked per category, or empty set on failure.
     */
    static EvokedSet computeAverages(const Raw& raw,
                                     const AverageDescription& desc,
                                     const Eigen::MatrixXi& events,
                                     std::string& log);

    //=========================================================================================================
    /**
     * Check each good channel's peak-to-peak amplitude against its rejection and flatness limits.
     *
     * @param[in] epoch     Epoch data (channels × samples) in SI units, in the channel order of @p info.
     * @param[in] info      Channel info.
     * @param[in] bads      List of bad channel names.
     * @param[in] rej       Rejection parameters.
     * @param[out] reason   Rejection reason string (set only when rejected).
     * @return True if the epoch passes. Missing samples or mismatched channel metadata cause rejection.
     * @since 3.0.0
     */
    static bool checkArtifacts(MatrixView<const double> epoch,
                               const Info& info,
                               const StringList& bads,
                               const RejectionParams& rej,
                               std::string& reason);

    /**
     * @brief Subtract baseline from each channel of an epoch.
     *
     * For each row (channel), the mean of the samples in [bminSamp, bminSamp+nBase)
     * is subtracted.
     *
     * @param[in,out] epoch     Data matrix (channels x samples) to correct in-place.
     * @param[in] bminSamp      First baseline sample (clamped to 0).
     * @param[in] bmaxSamp      Last baseline sample (clamped to epoch length - 1).
     */
    static void subtractBaseline(Eigen::MatrixXd& epoch, int bminSamp, int bmaxSamp);

public:
    Info info;                  /**< Measurement information. */
    std::vector<Evoked> evoked; /**< The evoked data sets. */
};
} // NAMESPACE

#endif // CORE_EVOKED_SET_H
