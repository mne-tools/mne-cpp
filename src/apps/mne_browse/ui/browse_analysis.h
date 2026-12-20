//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_analysis.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrowseAnalysis: the spectrum of a span and the topography at a time or of a span of the traces, as the
 *           Probe and Select span tools of MNE Browse ask for them, in tiles of their own.
 */

#ifndef MNE_BROWSE_ANALYSIS_H
#define MNE_BROWSE_ANALYSIS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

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

#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The sensors of one channel type on a topographic map as mne.viz.plot_topomap places them, with the rows of
 * the data each takes its value from.
 *
 * @since 3.0.0
 */
struct BrowseTopomapSensors
{
    std::string type;                               /**< "mag", "grad" or "eeg". */
    std::vector<viz::SensorLayout::Sensor> sensors; /**< On the map: magnetometers and gradiometer pairs in device x/y, EEG in head x/y. */
    std::vector<std::vector<int>> rows;             /**< The channels of each sensor: one, or the two of a gradiometer pair. */
    viz::Point center;                              /**< The centre of the head on the map. */
    double radius = 0.0;                            /**< Its radius, of the sphere fitted to the head shape, m. */
};

//=============================================================================================================
/**
 * The good channels of a type on a topographic map as mne.viz.plot_topomap places them (_auto_topomap_coords with
 * the sphere fitted to the head shape, its centre moved to device x/y with z = 0 for MEG as _adjust_meg_sphere does):
 * every magnetometer, every pair of gradiometers whose names differ only in the last character at the first of them,
 * every EEG electrode.
 *
 * @param[in] info  The measurement info.
 * @param[in] type  "mag", "grad" or "eeg".
 *
 * @return The sensors; none without channels of the type.
 *
 * @since 3.0.0
 */
[[nodiscard]] BrowseTopomapSensors browse_topomap_sensors(const Info& info, const std::string& type);

//=============================================================================================================
/**
 * @param[in] sensors   The sensors of a type.
 * @param[in] data      A value per channel of the info (rows), physical units.
 *
 * @return The value of each sensor in the unit shown (fT, fT/cm, µV): a magnetometer's or electrode's value, the
 *         RMS sqrt((b1^2 + b2^2) / 2) of a gradiometer pair, as MNE-Python merges them.
 *
 * @since 3.0.0
 */
[[nodiscard]] std::vector<double> browse_topomap_values(const BrowseTopomapSensors& sensors, const Eigen::VectorXd& data);

//=============================================================================================================
/**
 * @brief The spectrum of a span and the topography at a time or of a span of the session's traces, each in a figure
 * for a tile of its own, as the Probe and Select span tools ask for them.
 *
 * The data are those the traces show (BrowseSession::segment(): filtered with the active filter, projected with the
 * projectors that are on). The spectrum is Welch's estimate as Raw.compute_psd(method="welch", tmin, tmax) gives it
 * (Hamming windows of min(2048, n) samples without overlap, the mean of each removed), drawn as the mean power of
 * the good channels of the type and its 5th and 95th percentiles, in dB of the squared unit per Hz; the topography is the value at the time, or the mean over the span.
 *
 * @since 3.0.0
 */
class BrowseAnalysis
{
public:
    //=========================================================================================================
    /**
     * @param[in] session   The session; it outlives the analysis.
     *
     * @since 3.0.0
     */
    explicit BrowseAnalysis(BrowseSession& session);

    BrowseAnalysis(const BrowseAnalysis&) = delete;
    BrowseAnalysis& operator=(const BrowseAnalysis&) = delete;

    //=========================================================================================================
    /**
     * Computes the spectrum of the samples [first, last] for a channel type.
     *
     * @param[in] first     First absolute sample.
     * @param[in] last      Last absolute sample.
     * @param[in] type      "mag", "grad" or "eeg".
     *
     * @return Why not, e.g. a span of fewer than 16 samples; empty when shown.
     *
     * @since 3.0.0
     */
    std::string show_spectrum(int first, int last, const std::string& type);

    //=========================================================================================================
    /**
     * Computes the topography at a sample (first == last) or of the mean over [first, last] for a channel type.
     *
     * @param[in] first     First absolute sample.
     * @param[in] last      Last absolute sample.
     * @param[in] type      "mag", "grad" or "eeg".
     *
     * @return Why not, e.g. no channels with positions of the type; empty when shown.
     *
     * @since 3.0.0
     */
    std::string show_topomap(int first, int last, const std::string& type);

    /** @param[in] theme The window's theme. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** @param[in] metrics The window's text metrics. @since 3.0.0 */
    void set_text_metrics(const viz::TextMetrics* metrics);

    /** @return The view of the spectrum. @since 3.0.0 */
    [[nodiscard]] viz::FigureView& spectrum_view() noexcept
    {
        return *m_spectrumView;
    }

    /** @return The view of the topography. @since 3.0.0 */
    [[nodiscard]] viz::FigureView& topomap_view() noexcept
    {
        return *m_topomapView;
    }

    /** @return What the spectrum shows, e.g. "Magnetometers · 40.00–42.50 s"; empty before the first. @since 3.0.0 */
    [[nodiscard]] const std::string& spectrum_title() const noexcept
    {
        return m_spectrumTitle;
    }

    /** @return What the topography shows. @since 3.0.0 */
    [[nodiscard]] const std::string& topomap_title() const noexcept
    {
        return m_topomapTitle;
    }

    /** @return The frequencies of the spectrum shown, Hz. @since 3.0.0 */
    [[nodiscard]] const Eigen::RowVectorXd& frequencies() const noexcept
    {
        return m_frequencies;
    }

    /** @return The spectrum shown: a row per channel of the type, unit²/Hz. @since 3.0.0 */
    [[nodiscard]] const Eigen::MatrixXd& psd() const noexcept
    {
        return m_psd;
    }

    /** @return The names of its rows. @since 3.0.0 */
    [[nodiscard]] const std::vector<std::string>& psd_channels() const noexcept
    {
        return m_psdChannels;
    }

    /** @return The values of the topography shown, as on the map (fT, fT/cm, µV), and its sensors. @since 3.0.0 */
    [[nodiscard]] const std::vector<double>& topomap_values() const noexcept
    {
        return m_topomapValues;
    }

    /** @return The sensors of the topography shown. @since 3.0.0 */
    [[nodiscard]] const BrowseTopomapSensors& topomap_sensors() const noexcept
    {
        return m_topomapSensors;
    }

private:
    void draw_spectrum(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const;

    BrowseSession& m_session;
    viz::Theme m_theme;
    std::unique_ptr<viz::ChartFigure> m_spectrum;
    std::unique_ptr<viz::FigureView> m_spectrumView;
    std::unique_ptr<viz::TopoMapFigure> m_topomap;
    std::unique_ptr<viz::FigureView> m_topomapView;
    std::string m_spectrumTitle;
    std::string m_spectrumType;
    std::string m_topomapTitle;
    Eigen::RowVectorXd m_frequencies;
    Eigen::MatrixXd m_psd;
    std::vector<std::string> m_psdChannels;
    std::vector<double> m_topomapValues;
    BrowseTopomapSensors m_topomapSensors;
};

} // namespace mne

#endif // MNE_BROWSE_ANALYSIS_H
