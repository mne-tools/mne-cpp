//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     averagesets.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The evoked responses MNE Browse shows, in standard C++: loading, saving and their table cells.
 */

#ifndef MNEBROWSE_AVERAGESETS_H
#define MNEBROWSE_AVERAGESETS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/evoked_set.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <memory>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{

//=============================================================================================================
/**
 * The evoked data sets of the average window: one row per evoked response with the columns comment, epochs,
 * baseline, first sample, last sample and data. The window shows it through its item model.
 *
 * @since 3.0.0
 */
class AverageSets
{
public:
    /** Number of table columns. */
    static constexpr int columnCount = 6;

    //=========================================================================================================
    /**
     * @param[in] evokedSet   The evoked responses to show.
     *
     * @return Whether it holds evoked responses.
     */
    bool set(const mne::EvokedSet& evokedSet);

    //=========================================================================================================
    /**
     * Writes the evoked responses to a FIFF file.
     *
     * @param[in] path   The file.
     *
     * @return Whether they were written; false without evoked responses.
     */
    bool save(const std::filesystem::path& path) const;

    /** Removes the evoked responses. */
    void clear();

    /** @return Whether evoked responses are loaded. */
    bool isLoaded() const;

    /** @return The number of evoked responses. */
    int size() const;

    /**
     * @param[in] row   Row.
     *
     * @return The evoked response of @p row, or nullptr.
     */
    const mne::Evoked* evoked(int row) const;

    /** @return The measurement info of the set. */
    const mne::Info& info() const;

    /**
     * @param[in] row      Row, 0 <= row < size().
     * @param[in] column   Column, 0 <= column < columnCount.
     *
     * @return The text of the cell.
     */
    std::string cellText(int row, int column) const;

    /**
     * @param[in] column   Column.
     *
     * @return The title of @p column, empty for an invalid one.
     */
    static std::string columnTitle(int column);

private:
    std::shared_ptr<mne::EvokedSet> m_evokedSet = std::make_shared<mne::EvokedSet>(); /**< The evoked responses. */
    bool m_loaded = false;                                                            /**< Whether evoked responses are loaded. */
};

} // namespace MNEBROWSE

#endif // MNEBROWSE_AVERAGESETS_H
