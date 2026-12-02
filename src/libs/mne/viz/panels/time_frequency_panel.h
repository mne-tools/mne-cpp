//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     time_frequency_panel.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    TimeFrequencyPanel chooses the trial and the row a time-frequency plot shows.
 */

#ifndef VIZ_TIME_FREQUENCY_PANEL_H
#define VIZ_TIME_FREQUENCY_PANEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "panel.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief Tool panel of a time-frequency plot: the trial and the row (channel) it shows.
 *
 * @snippet ex_tf_plot/main.cpp time_frequency_panel_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TimeFrequencyPanel : public Panel
{
public:
    //=========================================================================================================
    /**
     * Constructs the panel with trial 0 and row 0.
     */
    TimeFrequencyPanel();

    ~TimeFrequencyPanel() override;

    //=========================================================================================================
    /**
     * @param[in] callback   Called with the trial and the row when either changed.
     */
    void set_callback(std::function<void(int trial, int row)> callback)
    {
        m_callback = std::move(callback);
    }

    //=========================================================================================================
    /**
     * Limits the choice to the data shown, clamping the current trial and row; the callback reports a change.
     *
     * @param[in] trials   Number of trials; the trial lies in [0, trials).
     * @param[in] rows     Number of rows; the row lies in [0, rows).
     *
     * @since 3.0.0
     */
    void set_counts(int trials, int rows);

    //=========================================================================================================
    /**
     * Shows @p trial and @p row, clamped to the counts; the callback reports a change once.
     *
     * @param[in] trial   Trial to show.
     * @param[in] row     Row to show.
     *
     * @since 3.0.0
     */
    void select(int trial, int row);

    /** @return The trial. */
    int trial() const;

    /** @return The row. */
    int row() const;

private:
    std::function<void(int, int)> m_callback; /**< Called on changes. */
    int m_listener = 0;                       /**< Listener on the form. */
    bool m_selecting = false;                 /**< select() reports its change once. */
};

} // namespace mne::viz

#endif // VIZ_TIME_FREQUENCY_PANEL_H
