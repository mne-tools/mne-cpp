//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     epochreview.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The epochs MNE Browse reviews, in standard C++: their order, inclusion, status and summary.
 */

#ifndef MNEBROWSE_EPOCHREVIEW_H
#define MNEBROWSE_EPOCHREVIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/epochs.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{

//=============================================================================================================
/**
 * The epochs of all event codes in one list sorted by sample, with the user's manual exclusions (bUserReject of
 * the epochs) and whether automatic rejections count. The epoch window shows it through its item model.
 *
 * @since 3.0.0
 */
class EpochReview
{
public:
    /** One reviewable epoch. */
    struct Entry
    {
        std::shared_ptr<mne::EpochData> epoch; /**< Backing epoch object with reject/exclude state. */
        int eventCode = 0;                     /**< Event code that created this epoch. */
        int absoluteSample = 0;                /**< Absolute trigger sample in the raw file. */
        int sample = 0;                        /**< Display sample relative to the loaded raw file. */
        double timeSeconds = 0.0;              /**< Trigger time in seconds relative to file start. */
    };

    //=========================================================================================================
    /**
     * Replaces the epochs, sorted by sample and then event code.
     *
     * @param[in] epochLists    One list of epochs per event code.
     * @param[in] eventCodes    The event code of each list.
     * @param[in] firstSample   First sample of the raw file.
     * @param[in] sfreq         Sampling frequency in Hz.
     */
    void setEpochs(const std::vector<mne::Epochs>& epochLists, const std::vector<int>& eventCodes, int firstSample, float sfreq);

    /** Removes all epochs. */
    void clear();

    /** @return The number of epochs. */
    int size() const;

    /**
     * @param[in] row   Row, 0 <= row < size().
     *
     * @return The epoch of @p row.
     */
    const Entry& entry(int row) const;

    /**
     * @param[in] respect   Whether automatically rejected epochs stay excluded.
     *
     * @return Whether this changed the setting.
     */
    bool setRespectAutoRejects(bool respect);

    /** @return Whether automatically rejected epochs stay excluded. */
    bool respectAutoRejects() const;

    /** @return Whether the user may include or exclude the epoch of @p row. @param[in] row   Row. */
    bool canToggle(int row) const;

    /**
     * Includes or excludes the epoch of @p row by hand.
     *
     * @param[in] row        Row.
     * @param[in] included   Whether it contributes to the evoked response.
     *
     * @return Whether this changed the epoch; false for an automatically rejected one while they stay excluded.
     */
    bool setIncluded(int row, bool included);

    /** @return Whether any manual exclusion was cleared. */
    bool resetManualExclusions();

    /** @return Whether the epoch of @p row contributes to the evoked response. @param[in] row   Row. */
    bool isIncluded(int row) const;

    /** @return "kept", "auto drop", "manual drop", "auto + manual" or "missing". @param[in] row   Row. */
    std::string statusText(int row) const;

    /** @return The absolute trigger sample of @p row, 0 for an invalid row. @param[in] row   Row. */
    int sampleAt(int row) const;

    /** @return How many epochs contribute, and how many are excluded automatically and by hand. */
    std::string summaryText() const;

    /** @return The largest peak-to-peak amplitude over the channels of every contributing epoch. */
    std::vector<double> ptpAmplitudes() const;

private:
    bool entryIsIncluded(const Entry& entry) const;

    std::vector<Entry> m_entries;      /**< Flattened list of all reviewable epochs. */
    bool m_bRespectAutoRejects = true; /**< True if automatic rejection remains active. */
};

} // namespace MNEBROWSE

#endif // MNEBROWSE_EPOCHREVIEW_H
