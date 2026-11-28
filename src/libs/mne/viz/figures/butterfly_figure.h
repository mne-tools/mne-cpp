//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     butterfly_figure.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ButterflyFigure: the averages of all shown channels overlaid, as a SceneFigure.
 */

#ifndef VIZ_BUTTERFLY_FIGURE_H
#define VIZ_BUTTERFLY_FIGURE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "average_layout_figure.h"
#include "butterfly_plot.h"
#include "display_list.h"
#include "scene_figure.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief The averages of the selected channels of the shown modalities drawn on top of each other, with the
 * stimulus line, the baseline and the time axis, as a SceneFigure.
 *
 * Each channel is scaled by its entry in the scale map; each average is coloured by its comment and drawn only if
 * its comment is active. Modalities are "MAG", "GRAD", "EEG", "EOG" and "MISC"; channels of modalities missing from
 * the modality map are hidden. The figure is not zoomable: it lays the ButterflyPlot out to the view size.
 * picture() renders it at any size, e.g. to export it with write_svg() or to_raster().
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ButterflyFigure : public SceneFigure
{
public:
    /** One average of a channel; the values are data[0], data[stride], ..., data[(samples - 1) stride]. */
    using Average = AverageLayoutFigure::Average;

    /** A channel, a row of the evoked data, and its averages. */
    struct Channel
    {
        int kind = 0;                  /**< Channel kind, which picks the modality and the scale. */
        int unit = 0;                  /**< Channel unit, which picks the modality and the scale of MEG channels. */
        bool bad = false;              /**< Bad channels are drawn faint. */
        std::vector<Average> averages; /**< The averages to draw. */
    };

    /** The time axis of the averages. */
    struct Timing
    {
        int samples = 0;            /**< Samples per average; without samples only the background is drawn. */
        int pre_stim_samples = 0;   /**< Samples before the stimulus. */
        float sfreq = 1.0f;         /**< Sampling frequency in Hz. */
        float baseline_from = 0.0f; /**< Start of the baseline in seconds relative to the stimulus. */
        float baseline_to = 0.0f;   /**< End of the baseline in seconds relative to the stimulus. */
        bool time_spacers = true;   /**< Whether a dashed line marks every 50 ms. */
        bool frozen = false;        /**< Whether the averages are frozen, drawn half transparent. */
    };

    //=========================================================================================================
    /**
     * Sets the channels, the rows of the evoked data.
     *
     * @param[in] channels   The channels by row.
     */
    void set_channels(std::vector<Channel> channels);

    //=========================================================================================================
    /**
     * @return The channels by row.
     */
    const std::vector<Channel>& channels() const
    {
        return m_channels;
    }

    //=========================================================================================================
    /**
     * @param[in] timing   The time axis.
     */
    void set_timing(Timing timing);

    //=========================================================================================================
    /**
     * @return The time axis.
     */
    const Timing& timing() const
    {
        return m_timing;
    }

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
     * @return Whether each modality is shown.
     */
    const std::map<std::string, bool>& modality_map() const
    {
        return m_modalities;
    }

    //=========================================================================================================
    /**
     * @param[in] rows   The rows of the channels to draw; the others are hidden.
     */
    void set_selected_channels(std::vector<int> rows);

    //=========================================================================================================
    /**
     * @return The rows of the channels to draw.
     */
    const std::vector<int>& selected_channels() const
    {
        return m_selection;
    }

    //=========================================================================================================
    /**
     * @param[in] activation   Whether each average, by comment, is drawn; averages missing here are not.
     */
    void set_average_activation(std::map<std::string, bool> activation);

    //=========================================================================================================
    /**
     * @param[in] colors   Colour of each average, by comment; averages missing here take the signal colour.
     */
    void set_average_colors(std::map<std::string, Color> colors);

    //=========================================================================================================
    /**
     * @param[in] color   Colour of averages without their own colour.
     */
    void set_signal_color(Color color);

    //=========================================================================================================
    /**
     * @return The colour of averages without their own colour.
     */
    Color signal_color() const
    {
        return m_signalColor;
    }

    //=========================================================================================================
    /**
     * @param[in] color   Colour behind the averages.
     */
    void set_background(Color color);

    //=========================================================================================================
    /**
     * @return The colour behind the averages.
     */
    Color background() const
    {
        return m_background;
    }

    //=========================================================================================================
    /**
     * @param[in] color   Colour of the frame, the zero line and the time lines and their labels.
     */
    void set_foreground(Color color);

    //=========================================================================================================
    /**
     * @return The colour of the frame, the zero line and the time lines and their labels.
     */
    Color foreground() const
    {
        return m_foreground;
    }

    //=========================================================================================================
    /**
     * @param[in] handler   Called when the figure is double-clicked, e.g. to freeze the averages; empty to let the
     *                      host handle double clicks.
     */
    void set_double_click_handler(std::function<void()> handler);

    //=========================================================================================================
    /**
     * @param[in] row   Row of a channel.
     *
     * @return Whether the channel is selected and its modality shown.
     */
    bool shown(int row) const;

    //=========================================================================================================
    /**
     * @return The plot as it is drawn: the shown channels with their active averages.
     */
    ButterflyPlot plot() const;

    //=========================================================================================================
    /**
     * Renders the figure on a picture of its own.
     *
     * @param[in] width    Width of the picture in pixels.
     * @param[in] height   Height of the picture in pixels.
     * @param[in] font     Font of the time labels.
     *
     * @return The picture.
     */
    DisplayList picture(double width, double height, const Font& font) const;

    Rect bounds() const override;
    void draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const override;
    bool zoomable() const override;
    void resize(double width, double height) override;
    bool double_click(Point point) override;

private:
    std::vector<Channel> m_channels;          /**< The channels by row. */
    Timing m_timing;                          /**< The time axis. */
    std::map<int, float> m_scales;            /**< Value at the top edge, by kind or unit. */
    std::map<std::string, bool> m_modalities; /**< Whether each modality is shown. */
    std::vector<int> m_selection;             /**< Rows of the channels to draw. */
    std::map<std::string, bool> m_activation; /**< Whether each average is drawn. */
    std::map<std::string, Color> m_colors;    /**< Colour of each average. */
    Color m_signalColor = Color::black();     /**< Colour of averages without their own. */
    Color m_background = Color::white();      /**< Colour behind the averages. */
    Color m_foreground = Color::black();      /**< Colour of the frame and the time axis. */
    std::function<void()> m_doubleClick;      /**< Called on a double click. */
    double m_width = 400.0;                   /**< Width of the view. */
    double m_height = 250.0;                  /**< Height of the view. */
};

} // namespace mne::viz

#endif // VIZ_BUTTERFLY_FIGURE_H
