//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_evoked_set.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Florian Schlembach <fschlembach@web.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     July 2012
 * @brief    Set of averaged evoked responses sharing a Info, with batch averaging driven by an ave-style description.
 *
 * A single ``*-ave.fif`` typically contains several @c FIFFB_EVOKED
 * blocks (one per stimulus condition / averaging category). @ref
 * mne::FiffEvokedSet groups them: a shared @ref mne::Info and a list of
 * @ref mne::Evoked instances, plus channel-picking and compensation
 * helpers that apply uniformly to the whole set.
 *
 * The batch averaging of computeAverages() is driven by the descriptor
 * structs of @c average_description.h in mne_core.
 */

#ifndef FIFF_EVOKED_SET_H
#define FIFF_EVOKED_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/average_description.h>
#include <mne/core/info.h>
#include <mne/core/evoked.h>
#include "fiff_global.h"
#include "fiff_types.h"
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <filesystem>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Raw;

//=============================================================================================================
/**
 * @brief Set of @ref Evoked instances sharing one @ref Info, plus channel-picking and compensation helpers.
 *
 * The on-disk shape of a ``*-ave.fif``: one @ref Info and one
 * @ref Evoked per @c FIFFB_EVOKED block (one per averaging
 * condition). Conversion utilities pick channels and shift compensation
 * state across the whole set in lock-step.
 *
 * @snippet ex_fiff_api/main.cpp fiff_evoked_set_usage
 */
class FIFFSHARED_EXPORT FiffEvokedSet
{
public:
    //=========================================================================================================
    /**
     * Constructs a fiff evoked data set.
     */
    FiffEvokedSet();

    //=========================================================================================================
    /**
     * Reads evoked data sets of a FIFF file, like read(); throws mne::Error if it cannot.
     *
     * @param[in] path         The file.
     * @param[in] conditions   Indices or comments of the averages to read, in this order; empty reads all.
     * @param[in] baseline     Interval to subtract the mean of, or none for no baseline correction.
     * @param[in] proj         Apply the SSP projectors of the file.
     */
    explicit FiffEvokedSet(const std::filesystem::path& path,
                           const std::vector<Evoked::Condition>& conditions = {},
                           const Evoked::Baseline& baseline = {},
                           bool proj = true);

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_FiffEvokedSet    Fiff evoked data set which should be copied.
     */
    FiffEvokedSet(const FiffEvokedSet& p_FiffEvokedSet);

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
    FiffEvokedSet& operator=(const FiffEvokedSet& other) = default;

    //=========================================================================================================
    /**
     * Destroys the fiff evoked data set.
     */
    ~FiffEvokedSet();

    //=========================================================================================================
    /**
     * Initializes fiff evoked data set.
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
     * @return the desired fiff evoked data set.
     */
    FiffEvokedSet pick_channels(const StringList& include = {},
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
    bool compensate_to(fiff_int_t to);

    //=========================================================================================================
    /**
     * fiff_find_evoked
     *
     * Find evoked data sets
     *
     * @param[out] p_FiffEvokedSet   The read evoked data set.
     *
     * @return true when any set was found, false otherwise.
     */
    bool find_evoked(const FiffEvokedSet& p_FiffEvokedSet) const;

    //=========================================================================================================
    /**
     * Reads evoked data sets of a FIFF file in one pass, like mne.read_evokeds.
     *
     * @param[in] path         The file.
     * @param[in] conditions   Indices or comments of the averages to read, in this order; empty reads all.
     * @param[in] baseline     Interval to subtract the mean of, or none for no baseline correction.
     * @param[in] proj         Apply the SSP projectors of the file.
     *
     * @return The evoked data sets, or why the file does not hold them.
     */
    [[nodiscard]] static mne::Expected<FiffEvokedSet> read(const std::filesystem::path& path,
                                                           const std::vector<Evoked::Condition>& conditions = {},
                                                           const Evoked::Baseline& baseline = {},
                                                           bool proj = true);

    //=========================================================================================================
    /**
     * Writes the evoked data sets to a FIFF file, like mne.write_evokeds.
     *
     * @param[in] path  The file.
     *
     * @return Nothing, or why the file cannot be written.
     */
    [[nodiscard]] mne::Expected<void> save(const std::filesystem::path& path) const;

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
    static FiffEvokedSet computeGrandAverage(const std::vector<FiffEvokedSet>& evokedSets);

    //=========================================================================================================
    /**
     * Compute epoch-based averages from raw data according to an averaging description.
     *
     * For each category in the description, matching events are epoched from the raw data,
     * artifact-rejected, baseline-corrected, and averaged into a Evoked entry.
     *
     * @param[in] raw           The raw data.
     * @param[in] desc          The averaging description (categories, rejection, etc.).
     * @param[in] events        Event matrix (nEvents x 3): [sample, from, to].
     * @param[out] log          Processing log output.
     * @return FiffEvokedSet containing one Evoked per category, or empty set on failure.
     */
    static FiffEvokedSet computeAverages(const Raw& raw,
                                         const AverageDescription& desc,
                                         const Eigen::MatrixXi& events,
                                         std::string& log);

    //=========================================================================================================
    /**
     * Check whether an epoch passes artifact rejection criteria.
     *
     * @param[in] epoch     Epoch data (nChannels x nSamples).
     * @param[in] info      Channel info.
     * @param[in] bads      List of bad channel names.
     * @param[in] rej       Rejection parameters.
     * @param[out] reason   Rejection reason string (set only when rejected).
     * @return true if epoch is clean (not rejected).
     */
    static bool checkArtifacts(const Eigen::MatrixXd& epoch,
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
    Info info;                  /**< FIFF measurement information. */
    std::vector<Evoked> evoked; /**< List of Fiff Evoked Data. */
};
} // NAMESPACE

#endif // FIFF_EVOKED_SET_H
