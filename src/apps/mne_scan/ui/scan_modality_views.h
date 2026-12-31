//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_modality_views.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The views of the MNE Scan window beyond sensor traces: head position, images (MRI frames and k-space,
 *           functional ultrasound, real-time fMRI slices), fNIRS optodes, haemoglobin traces and block averages, the
 *           closed loop of MRI, connectivity and electrode impedances.
 */

#ifndef MNE_SCAN_MODALITY_VIEWS_H
#define MNE_SCAN_MODALITY_VIEWS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_live_data.h"
#include "scan_view.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <deque>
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
 * @brief Operator monitor of the latest alpha power and frozen-baseline score.
 * @since 3.0.0
 */
class ScanAlphaView : public ScanView
{
public:
    /** Start with an empty gauge. @since 3.0.0 */
    explicit ScanAlphaView(const viz::Theme& theme);

    /** Apply a published alpha summary. Repeated versions never extend freshness. @since 3.0.0 */
    void set_result(const JSONObject& summary, std::int64_t now_ms);

    /** Withdraw the score after one second without an update. @since 3.0.0 */
    void expire(std::int64_t now_ms);

    /** Clear the gauge immediately, including on stop and connection loss. @since 3.0.0 */
    void clear(std::string status);

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    std::string m_status = "waiting";
    JSONObject m_summary;
    std::int64_t m_version = 0;
    std::int64_t m_updated = 0;
};

//=============================================================================================================
/**
 * @brief The head position of continuous HPI: displacement from the initial pose, the coils with their goodness
 * of fit, and the displacement over the last minute against the limit.
 *
 * @since 3.0.0
 */
class ScanHeadPositionView : public ScanView
{
public:
    /** @param[in] theme     The window's theme. @since 3.0.0 */
    explicit ScanHeadPositionView(const viz::Theme& theme);

    //=========================================================================================================
    /**
     * Adds a fit.
     *
     * @param[in] result    The published head position.
     * @param[in] time      Seconds of the acquisition when it arrived.
     *
     * @since 3.0.0
     */
    void add_fit(const ScanResultData& result, double time);

    /** @return Whether the node flagged translation or rotation in the latest fit. @since 3.0.0 */
    [[nodiscard]] bool above_limit() const;

    /** @return The newest displacement in mm; negative without a fit. @since 3.0.0 */
    [[nodiscard]] double displacement() const;

    /** @return The lowest goodness of fit of the newest fit; negative without one. @since 3.0.0 */
    [[nodiscard]] double worst_goodness() const;

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    std::deque<std::pair<double, double>> m_trend; // time, mm
    std::vector<double> m_goodness;
    double m_limit = 0.0;
    double m_rotation = 0.0;
    double m_rotationLimit = 0.0;
    bool m_aboveLimit = false;
    std::uint64_t m_version = 0;
};

//=============================================================================================================
/**
 * @brief An image on a dark well, as scanner images are shown in every theme: a reconstructed MRI frame, its k-space
 * filled line by line, a functional-ultrasound power-Doppler frame, or slices of a real-time fMRI volume with its
 * activation.
 *
 * @since 3.0.0
 */
class ScanImageView : public ScanView
{
public:
    /** What the view shows. */
    enum class Mode
    {
        Frame,   /**< A magnitude image, grey. */
        KSpace,  /**< The log magnitude of the image's k-space, the acquired lines bright. */
        Doppler, /**< A power-Doppler frame, hot colours. */
        Slices   /**< A slice of a volume with its activation over the running baseline. */
    };

    /** Orientation of a volume slice. */
    enum class Plane
    {
        Axial,    /**< z. */
        Sagittal, /**< x. */
        Coronal   /**< y. */
    };

    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] mode      What the view shows.
     *
     * @since 3.0.0
     */
    ScanImageView(const viz::Theme& theme, Mode mode);

    //=========================================================================================================
    /**
     * Shows a published MRI image (Frame and KSpace).
     *
     * @param[in] result    The image result.
     *
     * @since 3.0.0
     */
    void set_image(const ScanResultData& result);

    //=========================================================================================================
    /**
     * Shows the newest frame of an image or volume stream (Doppler and Slices).
     *
     * @param[in] stream    The stream.
     *
     * @since 3.0.0
     */
    void set_frame(const ScanStreamData& stream);

    /** @param[in] plane     The slice orientation of Slices. @since 3.0.0 */
    void set_plane(Plane plane);

    /** @param[in] logarithmic  Whether k-space is shown logarithmically. @since 3.0.0 */
    void set_logarithmic(bool logarithmic);

    /** @param[in] corners  Captions in the corners: top left, top right, bottom left, bottom right. @since 3.0.0 */
    void set_captions(std::vector<std::string> corners);

    /** @return Frames shown so far. @since 3.0.0 */
    [[nodiscard]] std::uint64_t frames() const
    {
        return m_frames;
    }

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    void make_image();

    Mode m_mode;
    Plane m_plane = Plane::Axial;
    bool m_log = true;
    Eigen::MatrixXd m_magnitude;
    Eigen::MatrixXcd m_complex;
    std::vector<float> m_volume;
    std::vector<double> m_mean;
    std::vector<double> m_variance;
    std::deque<std::vector<float>> m_recent; // the last volumes of the activation
    std::vector<float> m_activation;         // z of every voxel
    std::array<int, 3> m_shape{0, 0, 0};
    std::array<double, 3> m_voxel{1.0, 1.0, 1.0};
    std::array<int, 3> m_cursor{-1, -1, -1}; // the voxel the slices go through: the peak of the activation
    double m_peak = 0.0;
    int m_lines = -1;
    std::uint64_t m_frames = 0;
    std::vector<std::string> m_captions;
    std::shared_ptr<viz::Image> m_image;
    std::shared_ptr<viz::Image> m_overlay;
};

//=============================================================================================================
/**
 * @brief fNIRS optodes on the head: sources and detectors with each channel coloured by its scalp coupling index.
 *
 * @since 3.0.0
 */
class ScanOptodeView : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] stream    The fNIRS stream; it outlives the view.
     *
     * @since 3.0.0
     */
    ScanOptodeView(const viz::Theme& theme, const ScanStreamData& stream);

    //=========================================================================================================
    /**
     * Computes the scalp coupling index of every channel from the last seconds: the correlation of the cardiac
     * pulsation in HbO and HbR (0.7 to 2.5 Hz).
     *
     * @return Channel names and their index, 0 to 1.
     *
     * @since 3.0.0
     */
    std::vector<std::pair<std::string, double>> update_quality();

    /** @return Channels whose index is below 0.5. @since 3.0.0 */
    [[nodiscard]] int poor_channels() const;

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    const ScanStreamData& m_stream;
    std::vector<std::pair<std::string, double>> m_quality;
};

//=============================================================================================================
/**
 * @brief HbO and HbR of the fNIRS channels over the last two minutes, the task blocks shaded.
 *
 * @since 3.0.0
 */
class ScanHaemoglobinView : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] stream    The fNIRS stream; it outlives the view.
     *
     * @since 3.0.0
     */
    ScanHaemoglobinView(const viz::Theme& theme, const ScanStreamData& stream);

    /** @param[in] rows   Channel pairs shown at once. @since 3.0.0 */
    void set_visible_rows(int rows);

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    const ScanStreamData& m_stream;
    int m_visible = 6;
};

//=============================================================================================================
/**
 * @brief The block average of HbO and HbR over all channels, with its standard error, around the task onsets.
 *
 * @since 3.0.0
 */
class ScanBlockAverageView : public ScanView
{
public:
    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     * @param[in] stream    The fNIRS stream; it outlives the view.
     *
     * @since 3.0.0
     */
    ScanBlockAverageView(const viz::Theme& theme, const ScanStreamData& stream);

    /** @param[in] seconds   Length of a task block. @since 3.0.0 */
    void set_block(double seconds);

    /**
     * @return The task blocks complete in the history (2 s before the onset, the block and 10 s of recovery after),
     *         which the average holds. @since 3.0.0
     */
    [[nodiscard]] int blocks() const;

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    [[nodiscard]] double block_seconds() const;

    const ScanStreamData& m_stream;
    double m_block = 15.0;
};

//=============================================================================================================
/**
 * @brief A stage of a closed loop: what it is, its latency and its health.
 *
 * @since 3.0.0
 */
struct ScanClosedLoopStage
{
    viz::Icon icon = viz::Icon::Activity;                        /**< Icon. */
    std::string name;                                            /**< E.g. "Reconstruction". */
    std::string detail;                                          /**< E.g. the node. */
    double latency_ms = -1.0;                                    /**< Mean latency; negative if unknown. */
    viz::StatusSeverity severity = viz::StatusSeverity::Neutral; /**< Health. */
};

//=============================================================================================================
/**
 * @brief The closed loop of an MRI setup: the stages from the sequence to the feedback with their latencies, the
 * feedback path and the loop's latency budget.
 *
 * @since 3.0.0
 */
class ScanClosedLoopView : public ScanView
{
public:
    /** A stage of the loop. */
    using Stage = ScanClosedLoopStage;

    /** @param[in] theme     The window's theme. @since 3.0.0 */
    explicit ScanClosedLoopView(const viz::Theme& theme);

    //=========================================================================================================
    /**
     * @param[in] stages        The stages in order; the last feeds back to the first.
     * @param[in] feedback      Text on the feedback path.
     * @param[in] budget_ms     The loop's latency budget.
     *
     * @since 3.0.0
     */
    void set_loop(std::vector<Stage> stages, std::string feedback, double budget_ms);

    /** @return The loop's latency, the sum of the known stages. @since 3.0.0 */
    [[nodiscard]] double latency_ms() const;

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    std::vector<Stage> m_stages;
    std::string m_feedback;
    double m_budget = 100.0;
};

//=============================================================================================================
/**
 * @brief A published connectivity network: the matrix and the strongest connections on a circle.
 *
 * @since 3.0.0
 */
class ScanConnectivityView : public ScanView
{
public:
    /** @param[in] theme     The window's theme. @since 3.0.0 */
    explicit ScanConnectivityView(const viz::Theme& theme);

    /** @param[in] result    The network; nullptr for none yet. @since 3.0.0 */
    void set_result(std::shared_ptr<const ScanResultData> result);

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    std::shared_ptr<const ScanResultData> m_result;
};

//=============================================================================================================
/**
 * @brief Electrode impedances on the head or as a list, against a threshold.
 *
 * @since 3.0.0
 */
class ScanImpedanceView : public ScanView
{
public:
    /** @brief The impedance of one electrode. */
    struct Electrode
    {
        std::string name;                                   /**< Channel name. */
        double kohm = 0.0;                                  /**< Impedance in kOhm. */
        bool has_position = false;                          /**< Whether its position is known. */
        Eigen::Vector3f position = Eigen::Vector3f::Zero(); /**< Position in metres. */
    };

    /** @param[in] theme     The window's theme. @since 3.0.0 */
    explicit ScanImpedanceView(const viz::Theme& theme);

    /** @param[in] electrodes    The electrodes. @since 3.0.0 */
    void set_electrodes(std::vector<Electrode> electrodes);

    /** @param[in] kohm  The threshold in kOhm. @since 3.0.0 */
    void set_threshold(double kohm);

    /** @param[in] list  Whether the list is shown instead of the head. @since 3.0.0 */
    void set_list(bool list);

    /** @return Electrodes at or below the threshold. @since 3.0.0 */
    [[nodiscard]] int good() const;

    /** @return Electrodes. @since 3.0.0 */
    [[nodiscard]] int count() const
    {
        return static_cast<int>(m_electrodes.size());
    }

    std::string kind() const override;
    JSONObject inspect() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    [[nodiscard]] viz::StatusSeverity severity_of(double kohm) const;

    std::vector<Electrode> m_electrodes;
    double m_threshold = 10.0;
    bool m_list = false;
};

} // namespace mne

#endif // MNE_SCAN_MODALITY_VIEWS_H
