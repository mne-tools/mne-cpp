//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_signal_views.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The views of sensor signals in the MNE Scan window: live traces, spectrum, evoked responses (butterfly
 *           and sensor layout), topography and covariance.
 */

#ifndef MNE_SCAN_SIGNAL_VIEWS_H
#define MNE_SCAN_SIGNAL_VIEWS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_live_data.h"
#include "scan_view.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Live traces of a stream: mne_viz's real-time raw browser (viz::RawStreamBrowser, a SweepTraceSource in a
 * TraceBrowserClient) fed with the frames the window reads from the stream's display ring. The traces sweep from
 * the left, the cursor marks where the newest samples arrive, triggers are lines in the colours of their codes and
 * chips in the ruler, each channel type has its Clinical Calm colour. A double click freezes the display, a click on
 * a label marks a channel bad. Only the columns the sweep wrote are redrawn (damage regions).
 *
 * @since 3.0.0
 */
class ScanTraceView : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] stream    The stream; it outlives the view.
     *
     * @since 3.0.0
     */
    ScanTraceView(const viz::Theme& theme, const ScanStreamData& stream);

    ~ScanTraceView() override;

    ScanTraceView(const ScanTraceView&) = delete;
    ScanTraceView& operator=(const ScanTraceView&) = delete;

    //=========================================================================================================
    /**
     * Writes the frames of the stream that arrived since the last call into the sweep; the first call takes the
     * last window of the history.
     *
     * @return Frames written.
     *
     * @since 3.0.0
     */
    std::int64_t pull();

    //=========================================================================================================
    /**
     * Chooses the rows; the default is a clinical selection (gradiometers, magnetometers, EEG, EOG/ECG, the trigger).
     *
     * @param[in] channels  Channel indices of the stream; empty restores the default.
     *
     * @since 3.0.0
     */
    void set_channels(std::vector<int> channels);

    /** @return The shown channels. @since 3.0.0 */
    [[nodiscard]] const std::vector<int>& channels() const
    {
        return m_rows;
    }

    /** @param[in] seconds  Width of the sweep, 1 to 60 s. @since 3.0.0 */
    void set_window(double seconds);

    /** @return Width of the sweep in seconds. @since 3.0.0 */
    [[nodiscard]] double window() const
    {
        return m_window;
    }

    /** @param[in] factor   Gain over the default amplitude of each type; above 1 shows larger traces. @since 3.0.0 */
    void set_gain(double factor);

    /** @return The gain. @since 3.0.0 */
    [[nodiscard]] double gain() const
    {
        return m_gain;
    }

    /** @return The amplitude of half a row of the first shown type, as text, e.g. "60 fT/cm". @since 3.0.0 */
    [[nodiscard]] std::string scale_text() const;

    /** @param[in] rows    Rows shown at once, at least 4. @since 3.0.0 */
    void set_visible_rows(int rows);

    /** @return The browser that draws the traces, for tests. @since 3.0.0 */
    [[nodiscard]] const viz::RawStreamBrowser& browser() const
    {
        return m_browser;
    }

    /** @return The traces, which the tools of the window's palette work on. @since 3.0.0 */
    [[nodiscard]] viz::TraceBrowserClient& traces() noexcept
    {
        return m_browser.client();
    }

    std::string kind() const override;
    JSONObject inspect() const override;
    void attach(viz::RenderSurface* surface) override;
    void set_text_metrics(const viz::TextMetrics* metrics) override;
    void resize(const viz::RenderSurfaceSize& size) override;
    bool handle_pointer(const viz::PointerEvent& event) override;
    bool handle_wheel(const viz::WheelEvent& event) override;
    bool handle_key(const viz::KeyEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    std::string tooltip(double x, double y) const override;
    viz::GPUFrame frame(const viz::GPUFrameTarget& target) override;
    const viz::GPUResources& resources() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    [[nodiscard]] std::vector<int> default_rows() const;
    [[nodiscard]] bool live() const;
    void configure();
    void apply_theme();
    void apply_rows();
    void apply_scale();

    /** Height of the header above the browser, where the tile's quick controls float. */
    static constexpr double kTraceHeader = 52.0;

    const ScanStreamData& m_stream;
    viz::RawStreamBrowser m_browser;
    viz::SurfaceCompositor m_composite;
    viz::ApproximateTextMetrics m_approximate;
    const viz::TextMetrics* m_metrics = &m_approximate;
    std::uint64_t m_legendRevision = 0;
    Eigen::VectorXd m_offsets;
    std::vector<int> m_rows;
    bool m_defaultRows = true;
    bool m_configured = false;
    bool m_appliedDark = false;
    bool m_themeApplied = false;
    double m_window = 10.0;
    double m_gain = 1.0;
    int m_visible = 24;
    std::int64_t m_shown = -1;
};

//=============================================================================================================
/**
 * @brief Power spectral density of the last seconds of a stream, per sensor type: the mean on top of the channels,
 * the line frequency marked.
 *
 * @since 3.0.0
 */
class ScanSpectrumView : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] stream    The stream; it outlives the view.
     *
     * @since 3.0.0
     */
    ScanSpectrumView(const viz::Theme& theme, const ScanStreamData& stream);

    /** @param[in] hz   The line frequency, 50 or 60 Hz. @since 3.0.0 */
    void set_line_frequency(double hz);

    //=========================================================================================================
    /**
     * @param[in] type  A sensor type.
     *
     * @return Power at the line frequency over the median power of the band 1 to 45 Hz, in dB; nothing without data.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<double> line_noise_db(ScanChannelType type) const;

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    struct Curve
    {
        ScanChannelType type = ScanChannelType::Misc;
        std::vector<double> mean;
        std::vector<std::vector<double>> channels;
    };
    void compute() const;

    const ScanStreamData& m_stream;
    double m_lineHz = 50.0;
    mutable std::vector<Curve> m_curves;
    mutable std::vector<double> m_freqs;
    mutable std::uint64_t m_computed = 0;
};

//=============================================================================================================
/**
 * @brief An evoked response of a published "evoked" result: a butterfly of one sensor type with its global field
 * power and peak, or the responses on the sensor layout.
 *
 * @since 3.0.0
 */
class ScanEvokedView : public ScanView
{
public:
    /** How the response is shown. */
    enum class Mode
    {
        Butterfly, /**< All channels of a type over each other with the global field power. */
        Layout     /**< Each channel's response at its sensor's position on the head. */
    };

    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] stream    The stream with the channels' types and positions; it outlives the view.
     *
     * @since 3.0.0
     */
    ScanEvokedView(const viz::Theme& theme, const ScanStreamData& stream);

    //=========================================================================================================
    /**
     * @param[in] result        The latest evoked result; nullptr for none yet.
     * @param[in] condition     Index of the response shown.
     *
     * @since 3.0.0
     */
    void set_result(std::shared_ptr<const ScanResultData> result, int condition);

    /** @param[in] mode     Butterfly or layout. @since 3.0.0 */
    void set_mode(Mode mode);

    /** @param[in] type     Sensor type shown, e.g. Grad. @since 3.0.0 */
    void set_sensor_type(ScanChannelType type);

    /** @return The sensor type shown. @since 3.0.0 */
    [[nodiscard]] ScanChannelType sensor_type() const
    {
        return m_type;
    }

    /** @return The shown response's number of averages; 0 without data. @since 3.0.0 */
    [[nodiscard]] int averages() const;

    /** @return The condition's name, e.g. "Auditory left"; empty without data. @since 3.0.0 */
    [[nodiscard]] std::string condition_name() const;

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    void paint_butterfly(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter, const ScanEvokedResponse& response);
    void paint_layout(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter, const ScanEvokedResponse& response);
    [[nodiscard]] std::vector<int> rows_of(ScanChannelType type) const;

    const ScanStreamData& m_stream;
    std::shared_ptr<const ScanResultData> m_result;
    int m_condition = 0;
    Mode m_mode = Mode::Butterfly;
    ScanChannelType m_type = ScanChannelType::Grad;
};

//=============================================================================================================
/**
 * @brief The field map of one sensor type at the peak of an evoked response, interpolated over the head.
 *
 * @since 3.0.0
 */
class ScanTopographyView : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] stream    The stream with the channels' types and positions; it outlives the view.
     *
     * @since 3.0.0
     */
    ScanTopographyView(const viz::Theme& theme, const ScanStreamData& stream);

    //=========================================================================================================
    /**
     * @param[in] result        The latest evoked result; nullptr for none yet.
     * @param[in] condition     Index of the response shown.
     *
     * @since 3.0.0
     */
    void set_result(std::shared_ptr<const ScanResultData> result, int condition);

    /** @param[in] type     Sensor type mapped: Mag, Grad or EEG. @since 3.0.0 */
    void set_sensor_type(ScanChannelType type);

    /** @return The latency of the map in seconds, from the last paint. @since 3.0.0 */
    [[nodiscard]] double latency() const
    {
        return m_latency;
    }

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    const ScanStreamData& m_stream;
    std::shared_ptr<const ScanResultData> m_result;
    int m_condition = 0;
    ScanChannelType m_type = ScanChannelType::Mag;
    double m_latency = 0.0;
};

//=============================================================================================================
/**
 * @brief A published covariance as a correlation matrix, with the blocks of the sensor types and the effective number
 * of samples.
 *
 * @since 3.0.0
 */
class ScanCovarianceView : public ScanView
{
public:
    /** @param[in] theme     The window's theme. @since 3.0.0 */
    explicit ScanCovarianceView(const viz::Theme& theme);

    /** @param[in] result    The latest covariance; nullptr for none yet. @since 3.0.0 */
    void set_result(std::shared_ptr<const ScanResultData> result);

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    std::shared_ptr<const ScanResultData> m_result;
    std::shared_ptr<viz::Image> m_image;
    std::uint64_t m_imageVersion = 0;
};

} // namespace mne

#endif // MNE_SCAN_SIGNAL_VIEWS_H
