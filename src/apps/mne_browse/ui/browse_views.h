//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_views.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The views of MNE Browse, drawn by mne_viz in every backend: the raw traces, the averages as butterfly
 *           plots and in the sensor layout, the filter's frequency response and the noise covariance.
 */

#ifndef MNE_BROWSE_VIEWS_H
#define MNE_BROWSE_VIEWS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <browse_sample_cache.h>
#include <browse_session.h>

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** Runs a browse.* command for an action of a view. @since 3.0.0 */
using BrowseRunner = std::function<void(const std::string& id, const JSONObject& params)>;

/** Runs a task on the window's thread, from any thread (Application::post()). @since 3.0.0 */
using BrowsePoster = std::function<void(std::function<void()> task)>;

//=============================================================================================================
/**
 * @return The colour of the events and averages of an event id: the colour-blind safe palette of Okabe and Ito,
 *         lighter in a dark theme.
 *
 * @param[in] id        The event id.
 * @param[in] theme     The theme.
 *
 * @since 3.0.0
 */
[[nodiscard]] viz::Color browse_event_color(int id, const viz::Theme& theme);

//=============================================================================================================
/**
 * @brief The raw traces of the session in a TraceBrowserClient: the data around the view's time window (filtered
 * and projected as BrowseSession::segment() gives them), the overview bar of the whole recording
 * (BrowseSession::overview()), the channels of the view's selection with the theme's
 * colours and the view's scales, the bad channels, events and annotations. A click on a channel name, a drag of an
 * annotation and the scrolling run browse.* commands.
 *
 * A scroll that comes to rest at once (a key, a click) runs browse.view; a drag through the overview bar, the time
 * scroll bar or the traces and a glide run it once, when they end (TraceBrowserClient::scrolling()): meanwhile the
 * traces follow on their own. The samples come from a BrowseSampleCache that computes them ahead of the view on a
 * thread of its own; the window's thread only copies what it shows (half a window on either side) and draws what is
 * there until the rest arrives. A command (browse.view from a key, the palette or an agent) finds the samples of its
 * window there when it returns except for long FIR filters, which always wait for the background cache.
 *
 * @since 3.0.0
 */
class BrowseTraces
{
public:
    //=========================================================================================================
    /**
     * @param[in] session   The session; it outlives the traces.
     * @param[in] run       Runs the commands of the browser's actions.
     * @param[in] post      Runs a task on the window's thread: the overview of the whole recording is then computed
     *                      on a thread of its own and shown when it is done; empty to compute it at once.
     *
     * @since 3.0.0
     */
    BrowseTraces(BrowseSession& session, BrowseRunner run, BrowsePoster post = {});

    /** Stops the computation of the overview. @since 3.0.0 */
    ~BrowseTraces();

    BrowseTraces(const BrowseTraces&) = delete;
    BrowseTraces& operator=(const BrowseTraces&) = delete;
    BrowseTraces(BrowseTraces&&) = delete;
    BrowseTraces& operator=(BrowseTraces&&) = delete;

    /** @return Whether the overview of the current recording, filter and projectors is shown (not being computed). @since 3.0.0 */
    [[nodiscard]] bool overview_ready() const;

    /** @return The client the tile shows. @since 3.0.0 */
    [[nodiscard]] viz::TraceBrowserClient& client() noexcept
    {
        return *m_browser;
    }

    /** @param[in] theme   The window's theme. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** @param[in] change  What changed in the session. @since 3.0.0 */
    void update(BrowseSession::Change change);

    /** @return The samples around the view, computed ahead of it. @since 3.0.0 */
    [[nodiscard]] const BrowseSampleCache& sample_cache() const noexcept
    {
        return *m_cache;
    }

    /** @return The first and last absolute sample of the data loaded into the browser. @since 3.0.0 */
    [[nodiscard]] std::pair<int, int> loaded() const noexcept
    {
        return {m_loadedFirst, m_loadedLast};
    }

    //=========================================================================================================
    /**
     * Connects the tools of the window's palette with the traces: an annotation drawn with the Annotate tool runs
     * browse.annotations.add with its label (its colour draws the label's spans), a span drawn with Mark bad one
     * with the chosen BAD_ label, a click with Event browse.events.add with the chosen id, a moved event
     * browse.events.edit, Delete browse.annotations.remove or browse.events.remove, the Zoom tool browse.view and
     * browse.scales; what the Probe tool and the span actions show goes to @p analyse.
     *
     * @param[in] tools     The window's tools; they outlive the traces.
     * @param[in] analyse   Shows an analysis of the traces: "topomap" at a sample (first == last) or of the mean over
     *                      a span, "spectrum" of a span; the row (logical channel) it was asked on, -1 for none.
     *
     * @since 3.0.0
     */
    void set_tools(viz::ToolRegistry* tools, std::function<void(const std::string& what, int first, int last, int row)> analyse);

private:
    void reload_channels();
    void reload_data(bool force);
    void show_samples(int first, int span, bool now);
    void reload_overview();
    void show_overview(const BrowseOverview& overview);
    void join_finished(bool all);
    void apply_view();
    void apply_markers();
    [[nodiscard]] std::map<int, float> scale_map() const;

    BrowseSession& m_session;
    BrowseRunner m_run;
    viz::Theme m_theme;
    viz::ToolRegistry* m_tools = nullptr;
    std::function<void(const std::string&, int, int, int)> m_analyse;
    std::map<std::string, viz::Color> m_annotationColors; // Of the labels annotated with the Annotate tool, as it chose them
    std::unique_ptr<viz::TraceBuffer> m_buffer;
    std::unique_ptr<viz::TraceBrowserClient> m_browser;
    int m_loadedFirst = 0;
    int m_loadedLast = -1;
    bool m_applying = false;

    // The samples around the view, computed ahead of it
    std::unique_ptr<BrowseSampleCache> m_cache;
    int m_shownFirst = 0;
    int m_direction = 0;
    bool m_deferSamples = false;
    bool m_settling = false; // browse.view runs for where the person's scroll came to rest

    // The overview of the whole recording, computed on threads of their own
    struct Task
    {
        std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
        std::thread thread;
    };
    BrowsePoster m_post;
    std::vector<Task> m_overviewTasks;
    std::string m_overviewKey;
    std::string m_overviewShown;
    std::string m_overviewFile;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

//=============================================================================================================
/**
 * @brief One average of the session for one channel type as a butterfly plot: the channels in the colour of their
 * type, the global field power in the colour of the condition, the stimulus, the baseline, the time and amplitude
 * axes and the number of epochs averaged.
 *
 * @since 3.0.0
 */
class BrowseEvokedFigure : public viz::ButterflyFigure
{
public:
    /** @param[in] session   The session; it outlives the figure. @since 3.0.0 */
    explicit BrowseEvokedFigure(const BrowseSession& session);

    /** @param[in] theme   The window's theme. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** Reads the averages and the view again. @since 3.0.0 */
    void refresh();

    /** @return The colour of each condition by name. @since 3.0.0 */
    [[nodiscard]] const std::map<std::string, viz::Color>& condition_colors() const noexcept
    {
        return m_colors;
    }

    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;

private:
    const BrowseSession& m_session;
    viz::Theme m_theme;
    std::vector<Eigen::MatrixXd> m_data;
    std::map<std::string, viz::Color> m_colors;
    std::vector<std::pair<std::string, int>> m_legend;
    std::string m_header;
};

//=============================================================================================================
/**
 * @brief The averages of the session in the topographic layout of the sensors (mne_browse_raw's average display):
 * a small plot of every channel of the view's type at its place in the layout file of the system or of the
 * electrodes, every condition in its colour.
 *
 * @since 3.0.0
 */
class BrowseTopographyFigure : public viz::AverageLayoutFigure
{
public:
    /** @param[in] session   The session; it outlives the figure. @since 3.0.0 */
    explicit BrowseTopographyFigure(const BrowseSession& session);

    /** @param[in] theme   The window's theme. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** Reads the averages and the view again. @since 3.0.0 */
    void refresh(const std::map<std::string, viz::Color>& colors);

    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;

private:
    const BrowseSession& m_session;
    viz::Theme m_theme;
    std::vector<Eigen::MatrixXd> m_data;
    std::vector<std::pair<std::string, viz::Color>> m_legend;
};

//=============================================================================================================
/**
 * @brief The response of the session's filters as applied (FilterResponseFigure::set_filters()): the magnitude of
 * the band filter and the notch in dB re 1 with the pass-band edges and line frequencies (solid), the stop-band edges
 * (dashed) and the -3 and -6 dB levels, their group delay in ms and their impulse response, with the band, family,
 * length or order and phase in the title.
 *
 * @since 3.0.0
 */
class BrowseFilterFigure : public viz::FilterResponseFigure
{
public:
    /** @param[in] session   The session; it outlives the figure. @since 3.0.0 */
    explicit BrowseFilterFigure(const BrowseSession& session);

    /** @param[in] theme   The window's theme. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** Designs the filter of the session again. @since 3.0.0 */
    void refresh();

    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;

private:
    const BrowseSession& m_session;
    viz::Theme m_theme;
    int m_taps = 0;
    std::string m_problem; /**< Why the session's filter cannot be realised; empty if it can. */
};

//=============================================================================================================
/**
 * @brief The noise covariance of the session: its matrix by channel type (gradiometers, magnetometers, EEG) as
 * images normalised to the largest value, with the noise level of each type.
 *
 * @since 3.0.0
 */
class BrowseCovarianceFigure : public viz::SceneFigure
{
public:
    /** @param[in] session   The session; it outlives the figure. @since 3.0.0 */
    explicit BrowseCovarianceFigure(const BrowseSession& session);

    /** @param[in] theme   The window's theme. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** Reads the covariance again. @since 3.0.0 */
    void refresh();

    [[nodiscard]] viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    void resize(double width, double height) override;

private:
    struct Block
    {
        std::string title;
        std::string noise;
        viz::ImagePlot image;
    };

    const BrowseSession& m_session;
    viz::Theme m_theme;
    std::vector<Block> m_blocks;
    std::string m_caption;
    std::string m_detail;
    double m_width = 600.0;
    double m_height = 300.0;
};

} // namespace mne

#endif // MNE_BROWSE_VIEWS_H
