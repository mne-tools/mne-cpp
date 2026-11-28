//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     butterfly_panel.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ButterflyPanel: the averages of an evoked set overlaid in a ButterflyFigure.
 */

#ifndef VIZ_BUTTERFLY_PANEL_H
#define VIZ_BUTTERFLY_PANEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "../figures/butterfly_figure.h"
#include "average_layout_panel.h"
#include "panel.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class FiffInfo;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief Tool panel with the averages of all shown channels of an evoked set drawn on top of each other.
 *
 * The evoked data give the averages and bad channels by row, the measurement info the kinds and units, which
 * pick each channel's modality and scale. A selection of rows, or all rows, is drawn.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ButterflyPanel : public Panel
{
public:
    /** Reports of the panel. */
    struct Callbacks
    {
        std::function<void()> double_clicked; /**< The figure was double-clicked, e.g. to freeze the averages. */
    };

    //=========================================================================================================
    /**
     * Constructs a panel without channels.
     */
    ButterflyPanel();

    ~ButterflyPanel() override;

    //=========================================================================================================
    /**
     * @param[in] callbacks   The reports of the panel.
     */
    void set_callbacks(Callbacks callbacks);

    //=========================================================================================================
    /**
     * @return The figure of the averages.
     */
    ButterflyFigure& butterfly() const
    {
        return *m_butterfly;
    }

    //=========================================================================================================
    /**
     * @param[in] info   Kinds and units of the channels by row.
     */
    void set_info(std::shared_ptr<const FiffInfo> info);

    //=========================================================================================================
    /**
     * Shows the averages of an evoked set; the data must stay valid until the next call or clear_evoked().
     *
     * @param[in] evoked   The averages and bad channels.
     * @param[in] timing   The time axis of the averages.
     */
    void set_evoked(EvokedAverages evoked, ButterflyFigure::Timing timing);

    //=========================================================================================================
    /**
     * Removes the averages; only the background remains.
     */
    void clear_evoked();

    //=========================================================================================================
    /**
     * @param[in] scales   Value at the top edge, by channel kind, or by unit for MEG.
     */
    void set_scale_map(std::map<int, float> scales);

    //=========================================================================================================
    /**
     * @param[in] modalities   Whether each modality is shown: "MAG", "GRAD", "EEG", "EOG" and "MISC".
     */
    void set_modality_map(std::map<std::string, bool> modalities);

    //=========================================================================================================
    /**
     * Draws only the channels at @p rows.
     *
     * @param[in] rows   Rows of the channels.
     */
    void set_selected_channels(std::vector<int> rows);

    //=========================================================================================================
    /**
     * Draws all channels, also those of later evoked sets.
     */
    void show_all_channels();

    //=========================================================================================================
    /**
     * @param[in] colors   Colour of each average, by comment.
     */
    void set_average_colors(std::map<std::string, Color> colors);

    //=========================================================================================================
    /**
     * @return The colour of each average, by comment.
     */
    const std::map<std::string, Color>& average_colors() const
    {
        return m_colors;
    }

    //=========================================================================================================
    /**
     * Gives all averages, and those without a colour of their own, the same colour.
     *
     * @param[in] color   The colour.
     */
    void set_single_average_color(Color color);

    //=========================================================================================================
    /**
     * @param[in] activation   Whether each average, by comment, is drawn.
     */
    void set_average_activation(std::map<std::string, bool> activation);

    //=========================================================================================================
    /**
     * @return Whether each average, by comment, is drawn.
     */
    const std::map<std::string, bool>& average_activation() const
    {
        return m_activation;
    }

private:
    void update_channels();

    std::shared_ptr<ButterflyFigure> m_butterfly; /**< The averages. */
    std::shared_ptr<const FiffInfo> m_info;       /**< Kinds and units by row. */
    std::optional<EvokedAverages> m_evoked;       /**< The averages shown. */
    std::map<std::string, Color> m_colors;        /**< Colour of each average. */
    std::map<std::string, bool> m_activation;     /**< Whether each average is drawn. */
    bool m_showAll = false;                       /**< Whether all rows are drawn. */
    Callbacks m_callbacks;                        /**< Reports of the panel. */
};

} // namespace mne::viz

#endif // VIZ_BUTTERFLY_PANEL_H
