//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     epochs.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Epochs: trials cut from continuous data around events or at fixed lengths, as mne.Epochs.
 *
 * @ref mne::EpochData holds one trial: its data matrix, the event code and sample it is locked to, its time
 * window and its rejection flags. @ref mne::Epochs, the counterpart of MNE-Python's @c mne.Epochs, is the
 * list of trials read from a @ref mne::Raw around events (@ref mne::Epochs::readEpochs), with peak-to-peak
 * rejection, baseline correction, channel picking and averaging into a @ref mne::Evoked or, per event
 * category, an @ref mne::EvokedSet. Its static helpers cut continuous data matrices into fixed-length
 * epochs (@c mne.make_fixed_length_epochs), concatenate epoch sets (@c mne.concatenate_epochs) and average
 * them.
 */

#ifndef CORE_EPOCHS_H
#define CORE_EPOCHS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include <mne/base/string_utils.h>
#include "evoked.h"
#include "evoked_set.h"
#include "info.h"
#include "raw.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief One epoch (trial) of sensor data with its event, time window and rejection flags.
 *
 * tmin and tmax are the times of the first and the last sample relative to the event at eventSample, as
 * mne.Epochs.tmin and tmax. Epochs cut at fixed lengths (@ref Epochs::makeFixedLengthEpochs) have no event
 * (event and eventSample are -1); their times count from the first sample of the data.
 *
 * @snippet ex_fiff_structure/main.cpp fiff_epochs_usage
 *
 * @snippet ex_mne_api/main.cpp epochs_read_usage
 */
struct CORESHARED_EXPORT EpochData
{
    //=========================================================================================================
    /**
     * Applies baseline (mode=mean) correction to the epoch data.
     *
     * @param[in] baseline     time definition of the baseline in seconds [from, to].
     */
    void applyBaselineCorrection(const std::pair<float, float>& baseline);

    //=========================================================================================================
    /**
     * Reduces the data to the selected rows.
     *
     * @param[in] sel     The selected rows to keep.
     */
    void pick_channels(const Eigen::RowVectorXi& sel);

    //=========================================================================================================
    /**
     * Comparison of two epochs.
     *
     * @param[in] a     Epoch to compare.
     * @param[in] b     Epoch to compare with.
     *
     * @return true if equal; false otherwise.
     */
    friend bool operator==(const EpochData& a, const EpochData& b)
    {
        return (a.data == b.data &&
                a.event == b.event &&
                a.eventSample == b.eventSample &&
                a.tmin == b.tmin &&
                a.tmax == b.tmax &&
                a.bReject == b.bReject &&
                a.bUserReject == b.bUserReject);
    }

    //=========================================================================================================
    /**
     * Returns whether this epoch should be excluded from averaging.
     *
     * @param[in] respectAutoReject  Whether automatic artifact rejection should be honored.
     *
     * @return true when the epoch should be excluded.
     */
    bool isRejected(bool respectAutoReject = true) const
    {
        return bUserReject || (respectAutoReject && bReject);
    }

    Eigen::MatrixXd data;          /**< Epoch data (n_channels × n_times_per_epoch). */
    std::int32_t event = -1;       /**< The event code; -1 if the epoch is not locked to an event. */
    std::int32_t eventSample = -1; /**< The sample index of the triggering event; -1 if there is none. */
    double tmin = -1.0;            /**< Time of the first sample relative to the event, in seconds. */
    double tmax = -1.0;            /**< Time of the last sample relative to the event, in seconds. */
    bool bReject = false;          /**< Whether this epoch is to be rejected. */
    bool bUserReject = false;      /**< Whether this epoch was manually excluded by the user. */
};

//=============================================================================================================
/**
 * @brief Epochs read from raw data around events, as mne.Epochs: an ordered list of @ref EpochData sharing
 *        a measurement info, with rejection, baseline correction and averaging.
 *
 * The static helpers cut continuous data matrices into fixed-length epochs and concatenate and average them,
 * as @c mne.make_fixed_length_epochs and @c mne.concatenate_epochs.
 *
 * @snippet ex_mne_api/main.cpp epochs_read_usage
 *
 * @snippet ex_mne_api/main.cpp epochs_rejection_usage
 *
 * @snippet ex_fiff_structure/main.cpp fiff_epochs_usage
 */
class CORESHARED_EXPORT Epochs : public std::vector<std::shared_ptr<EpochData>>
{
public:
    //=========================================================================================================
    /**
     * Read the epochs from a raw file based on provided events.
     *
     * @param[in] raw            The raw data.
     * @param[in] events         The events provided in samples and event kind.
     * @param[in] tmin           The start time relative to the event in seconds.
     * @param[in] tmax           The end time relative to the event in seconds.
     * @param[in] event          The event kind.
     * @param[in, out] mapReject Peak-to-peak rejection thresholds per channel type (e.g. "grad", "mag", "eeg").
     * @param[in] lExcludeChs    List of channel names to exclude.
     * @param[in] picks          Which channels to pick.
     *
     * @return List of epochs with rejection flags set; empty if no matching events are found.
     */
    static Epochs readEpochs(const Raw& raw,
                             const Eigen::MatrixXi& events,
                             float tmin,
                             float tmax,
                             std::int32_t event,
                             const std::map<std::string, double>& mapReject,
                             const StringList& lExcludeChs = {},
                             const Eigen::RowVectorXi& picks = Eigen::RowVectorXi());

    //=========================================================================================================
    /**
     * Averages epoch list. Note that no baseline correction performed.
     *
     * @param[in] p_info     measurement info.
     * @param[in] first    First time sample.
     * @param[in] last     Last time sample.
     * @param[in] sel      Which epochs should be averaged (optional).
     * @param[in] proj     Apply SSP projection vectors (optional, default = false).
     *
     * @return Averaged evoked response; aspect_kind is FIFFV_ASPECT_STD_ERR with no data if the list is empty.
     */
    Evoked average(const Info& p_info,
                   std::int32_t first,
                   std::int32_t last,
                   Eigen::VectorXi sel = Eigen::VectorXi(),
                   bool proj = false) const;

    //=========================================================================================================
    /**
     * Applies baseline correction to the evoked data.
     *
     * @param[in] baseline     time definition of the baseline in seconds [from, to].
     */
    void applyBaselineCorrection(const std::pair<float, float>& baseline);

    //=========================================================================================================
    /**
     * Drop/Remove all epochs tagged as rejected
     */
    void dropRejected();

    //=========================================================================================================
    /**
     * Reduces all epochs to the selected rows.
     *
     * @param[in] sel     The selected rows to keep.
     */
    void pick_channels(const Eigen::RowVectorXi& sel);

    //=========================================================================================================
    /**
     * Checks the given matrix for artifacts beyond a threshold value.
     *
     * @param[in] data           The data matrix.
     * @param[in] pInfo      The fiff info.
     * @param[in] mapReject      The channel data types to scan for. EEG, MEG or EOG.
     * @param[in] lExcludeChs    List of channel names to exclude.
     *
     * @return   Whether a threshold artifact was detected.
     */
    static bool checkForArtifact(const Eigen::MatrixXd& data,
                                 const Info& pInfo,
                                 const std::map<std::string, double>& mapReject,
                                 const StringList& lExcludeChs = {});

    //=========================================================================================================
    /**
     * averageCategories
     *
     * Multi-category offline averaging. Reads epochs from raw data for multiple event types
     * and returns an EvokedSet with one Evoked per category.
     * Ported from average.c (MNE-C).
     *
     * @param[in] raw           The raw data.
     * @param[in] events        Event matrix (nEvents x 3): [sample, before, after].
     * @param[in] eventCodes    List of event codes, one per category.
     * @param[in] comments      List of category names/comments, one per category.
     * @param[in] tmin          Start of epoch relative to event (seconds).
     * @param[in] tmax          End of epoch relative to event (seconds).
     * @param[in] mapReject     Rejection thresholds (key = channel type string, value = threshold).
     * @param[in] baseline      Baseline interval [from, to] in seconds. If from==to, no baseline correction.
     * @param[in] proj          Apply SSP projection vectors (optional, default = false).
     *
     * @return EvokedSet containing one Evoked per category.
     */
    static EvokedSet averageCategories(const Raw& raw,
                                       const Eigen::MatrixXi& events,
                                       const std::vector<int>& eventCodes,
                                       const StringList& comments,
                                       float tmin,
                                       float tmax,
                                       const std::map<std::string, double>& mapReject = {},
                                       const std::pair<float, float>& baseline = std::pair<float, float>(0.0f, 0.0f),
                                       bool proj = false);

    //=========================================================================================================
    /**
     * Convenience function: reads epochs, optionally applies baseline correction and
     * artifact rejection, then returns the averaged evoked response.
     *
     * @param[in] raw               The raw data.
     * @param[in] matEvents         The events provided in samples and event kinds.
     * @param[in] fTMinS            The start time relative to the event in seconds.
     * @param[in] fTMaxS            The end time relative to the event in seconds.
     * @param[in] eventType         The event type.
     * @param[in] bApplyBaseline    Whether to use baseline correction (mode=mean).
     * @param[in] fTBaselineFromS   The start baseline correction time relative to the event in seconds.
     * @param[in] fTBaselineToS     The end baseline correction time relative to the event in seconds.
     * @param[in] mapReject         The thresholds per channel type to reject epochs.
     * @param[in] lExcludeChs       List of channel names to exclude.
     * @param[in] vecPicks          Which channels to pick.
     *
     * @return The averaged evoked data.
     */
    static Evoked computeAverage(const Raw& raw,
                                 const Eigen::MatrixXi& matEvents,
                                 float fTMinS,
                                 float fTMaxS,
                                 std::int32_t eventType,
                                 bool bApplyBaseline,
                                 float fTBaselineFromS,
                                 float fTBaselineToS,
                                 const std::map<std::string, double>& mapReject,
                                 const StringList& lExcludeChs = {},
                                 const Eigen::RowVectorXi& vecPicks = Eigen::RowVectorXi());

    //=========================================================================================================
    /**
     * @brief Create fixed-length epochs from continuous data.
     *
     * Segments the data matrix into non-overlapping (or overlapping) epochs
     * of the specified duration.
     *
     * @param[in] matData       Continuous data (n_channels × n_times).
     * @param[in] dSFreq        Sampling frequency in Hz.
     * @param[in] dDuration     Epoch duration in seconds.
     * @param[in] dOverlap      Overlap between epochs in seconds (default 0.0).
     * @param[in] bDropLast     Drop the last epoch if it's shorter than duration (default true).
     *
     * @return List of epoch data structures.
     */
    static std::vector<EpochData> makeFixedLengthEpochs(const Eigen::MatrixXd& matData,
                                                        double dSFreq,
                                                        double dDuration,
                                                        double dOverlap = 0.0,
                                                        bool bDropLast = true);

    //=========================================================================================================
    /**
     * @brief Concatenate multiple epoch sets into a single list.
     *
     * @param[in] epochSets     List of epoch sets to concatenate.
     *
     * @return Combined list of all epochs.
     */
    static std::vector<EpochData> concatenateEpochs(const std::vector<std::vector<EpochData>>& epochSets);

    //=========================================================================================================
    /**
     * @brief Compute the average (evoked response) across epochs.
     *
     * All epochs must have the same dimensions.
     * Returns an Evoked with data, nave, times, and aspect_kind populated.
     *
     * @param[in] epochs        List of epochs.
     * @param[in] dSFreq        Sampling frequency in Hz (used to compute times vector).
     * @param[in] comment       Comment string for the evoked (default "Average").
     *
     * @return Evoked with averaged data and metadata.
     */
    static Evoked averageEpochs(const std::vector<EpochData>& epochs,
                                double dSFreq,
                                const std::string& comment = "Average");

    //=========================================================================================================
    /**
     * @brief Extract data matrices from epoch structures.
     *
     * Convenience method to get a list of data matrices from epoch structures,
     * suitable for use with CSP, SPoC, SSD, etc.
     *
     * @param[in] epochs        List of epoch data.
     *
     * @return List of data matrices (n_channels × n_times).
     */
    static std::vector<Eigen::MatrixXd> toMatrixList(const std::vector<EpochData>& epochs);
};

} // namespace mne

#endif // CORE_EPOCHS_H
