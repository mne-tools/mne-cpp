//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_views.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The views of MNE Analyze besides the brain scenes: the MRI viewer (three planes with the crosshair of
 *           the pick), the evoked responses with the time shown, the steps of the cookbook and the structure of the
 *           file in the inspector.
 */

#ifndef MNE_ANALYZE_VIEWS_H
#define MNE_ANALYZE_VIEWS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <analyze_anatomy.h>
#include <analyze_mri_planes.h>
#include <analyze_session.h>

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <functional>
#include <memory>
#include <optional>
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
 * @brief The MRI viewer: the axial, coronal and sagittal planes of the session's MRI through the crosshair, in the
 * neurological convention with their directions written at the edges, the crosshair in the accent colour and its
 * position in MRI surface RAS, scanner RAS and voxels. A click in a plane moves the crosshair there. The BEM surfaces
 * and the scalp of the coregistration are drawn where they cut the planes, the sources and the digitized points near
 * them.
 *
 * @since 3.0.0
 */
class AnalyzeMriFigure : public viz::SceneFigure
{
public:
    /** @param[in] session  The session; it outlives the figure. */
    explicit AnalyzeMriFigure(AnalyzeSession& session);

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /** @param[in] clicked  Called with the point of surface RAS (metres) a click picked. */
    void set_click_handler(std::function<void(const Eigen::Vector3d& point)> clicked);

    /** Reads the session's MRI and crosshair again. */
    void refresh();

    /** @return The planes; nullptr before an MRI. */
    [[nodiscard]] const AnalyzeMriPlanes* planes() const
    {
        return m_planes.get();
    }

    /** @return Where each plane was drawn last: axial, coronal, sagittal. */
    [[nodiscard]] const std::array<viz::Rect, 3>& plane_rects() const
    {
        return m_rects;
    }

    /** @brief Where a BEM surface cuts the three planes. */
    struct Contour
    {
        std::string name;                                           /**< "inner skull", "outer skull" or "scalp". */
        viz::Color color;                                           /**< Its colour. */
        std::array<std::vector<AnalyzeContourSegment>, 3> segments; /**< Its segments in each plane: axial, coronal, sagittal. */
    };

    /** @return The BEM surfaces on the planes, when the layer "bem" is shown. */
    [[nodiscard]] const std::vector<Contour>& contours() const
    {
        return m_contours;
    }

    /** @brief A digitized point or MRI fiducial of the coregistration near a plane. */
    struct PointMark
    {
        Eigen::Vector2d at;        /**< Where it lies in the image of the plane: u across, v down, 0 to 1. */
        viz::Color color;          /**< Its colour: by its distance to the scalp, or the fiducial's. */
        double radius = 3.0;       /**< Its radius in pixels. */
        bool mri_fiducial = false; /**< Whether it is an MRI fiducial, drawn as a ring. */
    };

    /** @return The digitized points and MRI fiducials within 4 mm of each plane, when the coregistration has points and "digitizer" is shown. */
    [[nodiscard]] const std::array<std::vector<PointMark>, 3>& points() const
    {
        return m_points;
    }

    /** @brief A dipole near a plane: where it lies in the image and where its moment points. @since 3.0.0 */
    struct DipoleMark
    {
        Eigen::Vector2d at;                                  /**< Where it lies in the image of the plane: u across, v down, 0 to 1. */
        Eigen::Vector2d direction = Eigen::Vector2d::Zero(); /**< Its moment projected into the plane, in image units of u and v; zero across it. */
        viz::Color color;                                    /**< The colour of its arrow in the brain. */
        bool selected = false;                               /**< Whether it is the selected dipole. */
    };

    /** @return The dipoles within 3 mm of each plane, the selected one at the crosshair, when "dipoles" is shown. @since 3.0.0 */
    [[nodiscard]] const std::array<std::vector<DipoleMark>, 3>& dipoles() const
    {
        return m_dipoles;
    }

    /** @return The sources of the source space within 1.5 mm of each plane, in its image, when "source_space" is shown. */
    [[nodiscard]] const std::array<std::vector<Eigen::Vector2d>, 3>& sources() const
    {
        return m_sources;
    }

    viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    void resize(double width, double height) override;
    bool press(viz::Point point, viz::Modifier modifiers) override;

private:
    [[nodiscard]] std::array<viz::Rect, 3> layout() const;
    [[nodiscard]] bool has_legend() const;
    void cut_overlays();

    AnalyzeSession& m_session;
    viz::Theme m_theme;
    std::unique_ptr<AnalyzeMriPlanes> m_planes;
    std::vector<Contour> m_contours;
    std::array<std::vector<Eigen::Vector2d>, 3> m_sources;
    std::array<std::vector<PointMark>, 3> m_points;
    std::array<std::vector<DipoleMark>, 3> m_dipoles;
    std::array<std::shared_ptr<const viz::Image>, 3> m_images;
    std::array<double, 3> m_imagedAt{1e9, 1e9, 1e9};
    mutable std::array<viz::Rect, 3> m_rects;
    std::function<void(const Eigen::Vector3d&)> m_clicked;
    double m_width = 600.0;
    double m_height = 300.0;
};

//=============================================================================================================
/**
 * @brief The evoked responses of one channel type as a butterfly plot, with the time the views show and the peak
 * of the estimate marked. The mean before the stimulus is subtracted, as for the estimate and in MNE-Python's
 * mne.read_evokeds(baseline=(None, 0)); the bad channels of the file are left out, as Evoked.plot() does.
 *
 * @since 3.0.0
 */
class AnalyzeEvokedFigure : public viz::ButterflyFigure
{
public:
    /** @param[in] session  The session; it outlives the figure. */
    explicit AnalyzeEvokedFigure(AnalyzeSession& session);

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /** @param[in] type     The channel type shown: 0 gradiometers, 1 magnetometers, 2 EEG. */
    void set_channel_type(int type);

    /** Reads the session's evoked responses, condition and time again. */
    void refresh();

    /** @return The channels drawn: those of the type shown, without the bad channels of the file. */
    [[nodiscard]] std::vector<std::string> drawn_channels() const;

    /**
     * @param[in] channel   A channel name.
     * @param[in] time      Seconds after the stimulus.
     *
     * @return Its value drawn at the sample nearest @p time (the pre-stimulus mean subtracted), SI units; nothing for
     *         another channel or time.
     */
    [[nodiscard]] std::optional<double> value(const std::string& channel, double time) const;

    /** Compare one good channel across two averages on their native clocks. Empty IDs clear the overlay. @since 3.0.0 */
    [[nodiscard]] Expected<void> compare(const std::string& result, const std::string& reference, const std::string& channel);

    /** @return The IDs, channel, timing and cursor readings of the overlay, or an empty object. @since 3.0.0 */
    [[nodiscard]] JSONObject comparison() const;

    /** @return The x of the time cursor in a canvas of @p width x @p height; nothing without responses. */
    [[nodiscard]] std::optional<double> cursor_x(double width, double height) const;

    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;

private:
    AnalyzeSession& m_session;
    viz::Theme m_theme;
    std::shared_ptr<const EvokedSet> m_evoked;
    Eigen::MatrixXd m_data;           /**< The condition shown with the mean before the stimulus subtracted, as the estimate. */
    std::vector<std::string> m_names; /**< The channel of each row of m_data. */
    int m_type = 0;
    double m_time = 0.0;
    std::optional<double> m_peak;
    std::string m_comment;
    struct Overlay
    {
        std::string result;
        std::string reference;
        std::string channel;
        std::string unit;
        double rate = 0;
        std::vector<double> times;
        std::vector<double> values;
        std::weak_ptr<const EvokedSet> source;
        std::weak_ptr<const EvokedSet> other;
    };
    std::optional<Overlay> m_overlay;
};

//=============================================================================================================
/**
 * @brief The dipoles of the Dipoles step over time: the goodness of fit and the amplitude of each, in the colour of its
 * arrow in the brain, the selected one ringed, the time shown marked; a click selects the dipole nearest in time.
 *
 * @since 3.0.0
 */
class AnalyzeDipoleFigure : public viz::SceneFigure
{
public:
    /** @param[in] session  The session; it outlives the figure. */
    explicit AnalyzeDipoleFigure(AnalyzeSession& session);

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /** @param[in] clicked  Called with the index of the dipole a click selects. */
    void set_click_handler(std::function<void(int index)> clicked);

    /** Reads the session's dipoles and time again. */
    void refresh();

    /** @return The dipoles drawn; 0 without dipoles. */
    [[nodiscard]] int count() const;

    /** @return The title drawn: method, condition and the best fit; empty without dipoles. */
    [[nodiscard]] std::string title() const;

    viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    void resize(double width, double height) override;
    bool press(viz::Point point, viz::Modifier modifiers) override;

private:
    AnalyzeSession& m_session;
    viz::Theme m_theme;
    std::function<void(int)> m_clicked;
    mutable std::vector<std::pair<double, int>> m_columns; /**< The x of each dipole where it was drawn last. */
    double m_width = 600.0;
    double m_height = 400.0;
};

//=============================================================================================================
/**
 * @brief The label time courses of the Labels step: one line per label and mode over time, the time shown and the
 * stimulus marked, a legend of the labels and modes.
 *
 * @since 3.0.0
 */
class AnalyzeLabelFigure : public viz::SceneFigure
{
public:
    /** @param[in] session  The session; it outlives the figure. */
    explicit AnalyzeLabelFigure(AnalyzeSession& session);

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /** Reads the session's label time courses and time again. */
    void refresh();

    /** @return The lines drawn: label and mode of each. */
    [[nodiscard]] std::vector<std::string> lines() const;

    viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    void resize(double width, double height) override;

private:
    AnalyzeSession& m_session;
    viz::Theme m_theme;
    double m_width = 600.0;
    double m_height = 400.0;
};

//=============================================================================================================
/**
 * @brief The steps of the cookbook as a side panel: all seven as a timeline with what each does, its MNE-Python
 * functions and whether it works or which package brings it; or one step of a later package, which says what it will
 * do and what to do until then. A click on a step of the timeline goes there.
 *
 * @since 3.0.0
 */
class AnalyzeCookbookFigure : public viz::SceneFigure
{
public:
    /** @param[in] session  The session; it outlives the figure. */
    explicit AnalyzeCookbookFigure(AnalyzeSession& session);

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /** @param[in] step     The step shown alone; empty for the timeline of all steps. */
    void set_step(std::string step);

    /** @param[in] clicked  Called with the id of a step clicked in the timeline. */
    void set_click_handler(std::function<void(const std::string& step)> clicked);

    /** @return The step shown alone; empty for the timeline. */
    [[nodiscard]] const std::string& step() const
    {
        return m_step;
    }

    viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    void resize(double width, double height) override;
    bool press(viz::Point point, viz::Modifier modifiers) override;

private:
    double draw_step(viz::Canvas& canvas, const viz::TextMetrics& metrics, const AnalyzeStep& step, std::size_t index) const;
    double draw_timeline(viz::Canvas& canvas, const viz::TextMetrics& metrics) const;

    AnalyzeSession& m_session;
    viz::Theme m_theme;
    std::string m_step;
    std::function<void(const std::string&)> m_clicked;
    mutable std::vector<std::pair<viz::Rect, std::string>> m_rows;
    double m_width = 300.0;
    double m_height = 600.0;
    mutable double m_contentHeight = 0.0; /**< The height of what draw() laid out last; bounds() reports it. */
};

//=============================================================================================================
/**
 * @brief The empty state of a view that has nothing to show yet: what it shows and how to fill it, e.g. the brain
 * without a subject.
 *
 * @since 3.0.0
 */
class AnalyzeEmptyFigure : public viz::SceneFigure
{
public:
    AnalyzeEmptyFigure();

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /**
     * @param[in] icon      What the view shows.
     * @param[in] title     E.g. "No subject".
     * @param[in] hint      What fills it.
     */
    void set_text(viz::Icon icon, std::string title, std::string hint);

    /** @return The title shown. */
    [[nodiscard]] const std::string& title() const
    {
        return m_title;
    }

    viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    void resize(double width, double height) override;

private:
    viz::Theme m_theme;
    viz::Icon m_icon = viz::Icon::Brain;
    std::string m_title;
    std::string m_hint;
    double m_width = 400.0;
    double m_height = 300.0;
};

//=============================================================================================================
/**
 * @brief Playback of the time course: play and pause, the time shown, the speed (0.25 to 4), real time and loop, and a
 * timeline to scrub - the largest |value| of the estimate over its sources at each time (else of the gradiometers
 * of the evoked responses), the stimulus and the time shown as a cursor. Each control runs analyze.view.playback; a
 * press or drag on the timeline moves the time live and gives one undoable analyze.view.time when it ends.
 *
 * @since 3.0.0
 */
class AnalyzeTimelineFigure : public viz::SceneFigure
{
public:
    /** The height the figure needs, in pixels. */
    static constexpr double kHeight = 156.0;

    /** @param[in] session  The session; it outlives the figure. */
    explicit AnalyzeTimelineFigure(AnalyzeSession& session);

    /** @param[in] theme    The window's theme. */
    void set_theme(const viz::Theme& theme);

    /** Reads the session's timeline and view again. */
    void refresh();

    /** @param[in] run  Runs a command with its parameters, e.g. analyze.view.playback {"playing": true}. */
    void set_command_handler(std::function<void(const std::string& id, const JSONObject& params)> run);

    /** @param[in] scrub    Moves the time while the timeline is dragged; done is true when the drag ends. */
    void set_scrub_handler(std::function<void(double time, bool done)> scrub);

    /** @return The course drawn, one value per sample, 0 to 1; empty without a timeline. */
    [[nodiscard]] const std::vector<double>& course() const
    {
        return m_course;
    }

    viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    void resize(double width, double height) override;
    bool press(viz::Point point, viz::Modifier modifiers) override;
    void drag(viz::Point point) override;
    void release(viz::Point point) override;

private:
    [[nodiscard]] double time_at(double x) const;
    [[nodiscard]] viz::Rect track() const;

    AnalyzeSession& m_session;
    viz::Theme m_theme;
    std::optional<AnalyzeTimeline> m_timeline;
    std::vector<double> m_course;
    const void* m_courseOf = nullptr;
    std::function<void(const std::string&, const JSONObject&)> m_run;
    std::function<void(double, bool)> m_scrub;
    mutable std::vector<std::pair<viz::Rect, std::string>> m_hits;
    bool m_scrubbing = false;
    double m_width = 320.0;
    double m_height = kHeight;
};

//=============================================================================================================
/**
 * @brief The structure of the file shown in the File contents tile: the FIFF block and tag tree, the MNA document or the
 * parts of the file, as an expandable tree.
 *
 * @since 3.0.0
 */
class AnalyzeStructurePanel : public viz::Panel
{
public:
    AnalyzeStructurePanel();

    /** @param[in] content  The file; nullptr empties the tree. */
    void set_file(const AnalyzeFileContent* content);

    /** @return The tree. */
    [[nodiscard]] viz::ItemTree& items()
    {
        return *m_items;
    }

private:
    std::shared_ptr<viz::ItemTree> m_items;
};

} // namespace mne

#endif // MNE_ANALYZE_VIEWS_H
