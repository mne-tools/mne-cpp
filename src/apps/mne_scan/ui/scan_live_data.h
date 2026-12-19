//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_live_data.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The live data of the MNE Scan window: streams read from the service's display rings in shared memory
 *           (ScanStreamData) and published results decoded from their CBOR form (ScanResultData).
 */

#ifndef MNE_SCAN_LIVE_DATA_H
#define MNE_SCAN_LIVE_DATA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief What a channel of a live view measures.
 *
 * @since 3.0.0
 */
enum class ScanChannelType
{
    Grad,  /**< MEG planar gradiometer (T/m). */
    Mag,   /**< MEG magnetometer (T). */
    EEG,   /**< EEG electrode (V). */
    EOG,   /**< Electro-oculogram (V). */
    ECG,   /**< Electrocardiogram (V). */
    EMG,   /**< Electromyogram (V). */
    Stim,  /**< Trigger channel. */
    HbO,   /**< fNIRS oxygenated haemoglobin (M). */
    HbR,   /**< fNIRS deoxygenated haemoglobin (M). */
    FNIRS, /**< Other fNIRS signals (optical density, amplitude). */
    Voxel, /**< A pixel or voxel of an image stream. */
    Misc   /**< Anything else. */
};

//=============================================================================================================
/**
 * @param[in] type  A channel type as stream.info names it, e.g. "grad".
 *
 * @return The type; Misc for unknown names.
 *
 * @since 3.0.0
 */
ScanChannelType scan_channel_type(std::string_view type);

//=============================================================================================================
/**
 * @param[in] type  A channel type.
 *
 * @return The colour family of its traces.
 *
 * @since 3.0.0
 */
viz::Theme::TraceType scan_trace_type(ScanChannelType type);

//=============================================================================================================
/**
 * @param[in] type  A channel type.
 *
 * @return The amplitude shown as half a row of a trace browser, in SI units (60 fT/cm for gradiometers, ...).
 *
 * @since 3.0.0
 */
double scan_default_scale(ScanChannelType type);

//=============================================================================================================
/**
 * @param[in] type      A channel type.
 * @param[in] value     An amplitude in SI units.
 *
 * @return The amplitude in the unit clinicians read, e.g. "60 fT/cm", "50 µV", "4 µM".
 *
 * @since 3.0.0
 */
std::string scan_amplitude_text(ScanChannelType type, double value);

//=============================================================================================================
/**
 * @brief A channel of a live view, as stream.info describes it.
 *
 * @since 3.0.0
 */
struct ScanChannel
{
    std::string name;                                   /**< E.g. "MEG 0113". */
    ScanChannelType type = ScanChannelType::Misc;       /**< What it measures. */
    int index = 0;                                      /**< Row in the service's signal. */
    bool bad = false;                                   /**< Marked bad. */
    bool has_position = false;                          /**< Whether position is known. */
    Eigen::Vector3f position = Eigen::Vector3f::Zero(); /**< Sensor position (loc[0..2]) in metres. */
    Eigen::Vector3f source = Eigen::Vector3f::Zero();   /**< fNIRS: the source optode (loc[3..5]) in metres. */
    Eigen::Vector3f detector = Eigen::Vector3f::Zero(); /**< fNIRS: the detector optode (loc[6..8]) in metres. */
};

//=============================================================================================================
/**
 * @brief The geometry of an image stream (channels are voxels, x fastest).
 *
 * @since 3.0.0
 */
struct ScanStreamGeometry
{
    std::string kind{"none"};                        /**< "none", "image", "volume" or "kspace". */
    std::array<int, 3> shape{0, 0, 0};               /**< nx, ny, nz. */
    std::array<double, 3> voxel_size{0.0, 0.0, 0.0}; /**< Edge lengths in mm. */
};

//=============================================================================================================
/**
 * @brief A live stream of the service: the display ring of a display_output node, read into a history of the last
 * seconds, with the triggers found on its stimulus channel or, for a stream without one, the triggers the service
 * logged for its source (add_trigger(), e.g. the task blocks of fNIRS and fUS). Triggers are kept for the last minute
 * (the event strip) or the history, whichever is longer. Read on the window's thread (pull() once per frame).
 *
 * @since 3.0.0
 */
class ScanStreamData
{
public:
    /** @brief A trigger found on the stimulus channel or added by add_trigger(). */
    struct Trigger
    {
        std::int64_t frame = 0;    /**< Frame of the onset, counted from the first frame read; may lie before oldest(). */
        int code = 0;              /**< Value of the channel after the onset. */
        std::int64_t duration = 0; /**< Frames of a trigger with a length, e.g. a task block; 0 for an onset. @since 3.0.0 */
    };

    //=========================================================================================================
    /**
     * Sets the channels and the rate.
     *
     * @param[in] node      The display_output node.
     * @param[in] info      The result of stream.info for the node.
     * @param[in] seconds   Seconds the history keeps.
     *
     * @since 3.0.0
     */
    void configure(std::string node, const JSONObject& info, double seconds = 12.0);

    //=========================================================================================================
    /**
     * Attaches the ring the frames are read from.
     *
     * @param[in] ring  The ring in shared memory; nullptr detaches.
     *
     * @since 3.0.0
     */
    void attach(std::shared_ptr<DisplayRing> ring);

    //=========================================================================================================
    /**
     * Appends frames, e.g. in tests or from another source than a ring.
     *
     * @param[in] frames    Channels x frames.
     *
     * @since 3.0.0
     */
    void append(const Eigen::MatrixXd& frames);

    //=========================================================================================================
    /**
     * Reads every frame the ring holds into the history.
     *
     * @return Frames read.
     *
     * @since 3.0.0
     */
    std::size_t pull();

    /** @return The node. @since 3.0.0 */
    [[nodiscard]] const std::string& node() const
    {
        return m_node;
    }

    /** @return The channels. @since 3.0.0 */
    [[nodiscard]] const std::vector<ScanChannel>& channels() const
    {
        return m_channels;
    }

    /** @return Frames per second. @since 3.0.0 */
    [[nodiscard]] double sfreq() const
    {
        return m_sfreq;
    }

    /** @return The geometry of an image stream. @since 3.0.0 */
    [[nodiscard]] const ScanStreamGeometry& geometry() const
    {
        return m_geometry;
    }

    /** @return Frames read since configure(). @since 3.0.0 */
    [[nodiscard]] std::int64_t frames() const
    {
        return m_frames;
    }

    /** @return Frames the history holds. @since 3.0.0 */
    [[nodiscard]] std::int64_t capacity() const
    {
        return m_capacity;
    }

    /** @return The oldest frame still in the history. @since 3.0.0 */
    [[nodiscard]] std::int64_t oldest() const
    {
        return std::max<std::int64_t>(0, m_frames - m_capacity);
    }

    //=========================================================================================================
    /**
     * @param[in] channel   A channel.
     * @param[in] frame     A frame between oldest() and frames() - 1.
     *
     * @return Its value; 0 outside the history.
     *
     * @since 3.0.0
     */
    [[nodiscard]] float value(int channel, std::int64_t frame) const;

    //=========================================================================================================
    /**
     * @param[in] frame     A frame.
     *
     * @return Its time in seconds since the start of the acquisition, from the service's sample indices.
     *
     * @since 3.0.0
     */
    [[nodiscard]] double time_of(std::int64_t frame) const;

    /** @return The service's sample index of the newest frame. @since 3.0.0 */
    [[nodiscard]] std::uint64_t last_sample() const
    {
        return m_lastSample;
    }

    //=========================================================================================================
    /**
     * Adds a trigger the service logged for the stream's source (a "trigger" event), for a stream without a stimulus
     * channel. A trigger of a sample not read yet is placed when its frame arrives.
     *
     * @param[in] sample     Its sample in the service's sample indices (those of the ring, of the reference source).
     * @param[in] code       Its code.
     * @param[in] duration   Its length in samples; 0 for an onset.
     *
     * @since 3.0.0
     */
    void add_trigger(std::int64_t sample, int code, std::int64_t duration = 0);

    /** @return Whether the stream has a stimulus channel, whose onsets are its triggers. @since 3.0.0 */
    [[nodiscard]] bool has_stimulus_channel() const
    {
        return m_stim >= 0;
    }

    /** @return The triggers of the last minute or the history, oldest first. @since 3.0.0 */
    [[nodiscard]] const std::deque<Trigger>& triggers() const
    {
        return m_triggers;
    }

    /** @return Frames the ring dropped because the window read too slowly. @since 3.0.0 */
    [[nodiscard]] std::uint64_t overruns() const;

    /** @return Changes whenever frames arrive. @since 3.0.0 */
    [[nodiscard]] std::uint64_t revision() const
    {
        return m_revision;
    }

    //=========================================================================================================
    /**
     * @param[in] type  A channel type.
     *
     * @return Index of the first channel of the type, or -1.
     *
     * @since 3.0.0
     */
    [[nodiscard]] int first_of(ScanChannelType type) const;

    //=========================================================================================================
    /**
     * @param[in] name  A channel name.
     *
     * @return Its index, or -1.
     *
     * @since 3.0.0
     */
    [[nodiscard]] int index_of(std::string_view name) const;

private:
    struct PendingTrigger
    {
        std::int64_t sample = 0;
        int code = 0;
        std::int64_t duration = 0;
    };

    void store(const double* frame, std::uint64_t sample);
    void place_trigger(const PendingTrigger& trigger, std::int64_t frame, std::uint64_t sample);
    void drop_old_triggers();

    std::string m_node;
    std::vector<ScanChannel> m_channels;
    ScanStreamGeometry m_geometry;
    double m_sfreq = 0.0;
    double m_decimation = 1.0;
    std::shared_ptr<DisplayRing> m_ring;
    std::vector<float> m_history; // channels x capacity, frame after frame
    std::int64_t m_capacity = 0;
    std::int64_t m_frames = 0;
    std::uint64_t m_lastSample = 0;
    std::deque<Trigger> m_triggers;
    std::deque<PendingTrigger> m_pending; // added triggers whose frame has not arrived, by sample
    std::int64_t m_triggerFrames = 0;     // frames the triggers are kept
    int m_stim = -1;
    float m_lastStim = 0.f;
    std::vector<double> m_readBuffer;
    std::vector<std::uint64_t> m_readSamples;
    std::uint64_t m_revision = 0;
};

//=============================================================================================================
/**
 * @brief One evoked response of a published "evoked" result.
 *
 * @since 3.0.0
 */
struct ScanEvokedResponse
{
    std::string comment;  /**< The condition, e.g. "1" or "Auditory left". */
    int nave = 0;         /**< Averaged epochs. */
    double tmin = 0.0;    /**< Time of the first sample in s. */
    double sfreq = 0.0;   /**< Samples per second. */
    Eigen::MatrixXd data; /**< Channels x samples. */
};

//=============================================================================================================
/**
 * @brief A published result of a node, decoded from observe.result's CBOR form.
 *
 * @since 3.0.0
 */
struct ScanResultData
{
    std::string node;                       /**< The node. */
    std::string name;                       /**< The result, e.g. "evoked". */
    std::string kind;                       /**< "evoked", "covariance", "head_position", "image", "network", "estimate". */
    std::vector<std::string> channels;      /**< Channel names of evoked responses and covariances. */
    std::vector<ScanEvokedResponse> evoked; /**< Evoked responses. */
    Eigen::MatrixXd matrix;                 /**< Covariance, image magnitude (rows y), network or estimate (a column). */
    Eigen::MatrixXcd image;                 /**< Image: the complex image of the first coil (rows y), for its k-space. */
    Eigen::MatrixXd transform;              /**< Head position: device to head transformation (4 x 4). */
    Eigen::VectorXd values;                 /**< Head position: goodness of fit per coil. */
    Eigen::VectorXd errors;                 /**< Head position: coil errors in m. */
    Eigen::VectorXd course;                 /**< Estimate of an average: time course of its largest source (scalars tmin, sfreq). @since 3.0.0 */
    Eigen::VectorXd largest;                /**< Estimate of an average: the largest magnitude over the sources at every time. @since 3.0.0 */
    JSONObject scalars;                     /**< Other members: version, movement, rotation, frame, lines, nave, ... */
};

//=============================================================================================================
/**
 * @brief The source space of a source estimate, as stream.source_space describes it: per hemisphere a mesh of the used
 * triangulation whose first vertices are the sources, in the order of the estimate's values (left, then right); or the
 * positions of the sources of a volume.
 *
 * @since 3.0.0
 */
struct ScanSourceSpace
{
    /** @brief One hemisphere. */
    struct Hemisphere
    {
        int hemi = 0;               /**< 0 left, 1 right. */
        bool volume = false;        /**< A volume: the positions of its sources, no triangles. @since 3.0.0 */
        int np = 0;                 /**< Vertices of the full cortical surface. */
        int nuse = 0;               /**< Sources: the first vertices, in the order of the estimate's values. */
        Eigen::VectorXi vertices;   /**< The surface vertices of the mesh: the sources, then those its triangles reach. */
        Eigen::MatrixX3f positions; /**< Their positions in m. */
        Eigen::MatrixX3i triangles; /**< Triangles, indices into vertices. */
    };

    std::string subject;                 /**< The subject, e.g. "sample". */
    std::vector<Hemisphere> hemispheres; /**< Left, then right. */

    /** @return The sources of both hemispheres. @since 3.0.0 */
    [[nodiscard]] Eigen::Index sources() const;
};

/**
 * Decodes the answer of stream.source_space.
 *
 * @param[in] result    {"node", "encoding": "cbor", "data": base64}.
 *
 * @return The source space, or nothing if it cannot be decoded or is inconsistent.
 *
 * @since 3.0.0
 */
std::optional<ScanSourceSpace> decode_scan_source_space(const JSONObject& result);

/**
 * Decodes the result of observe.result with encoding "cbor".
 *
 * @param[in] result    {"node", "name", "encoding": "cbor", "data": base64}.
 *
 * @return The data, or nothing if it cannot be decoded.
 *
 * @since 3.0.0
 */
std::optional<ScanResultData> decode_scan_result(const JSONObject& result);

//=============================================================================================================
/**
 * Projects sensor positions on a helmet or scalp to the plane of a topographic map: azimuthal equidistant around the
 * top of the head.
 *
 * @param[in] positions     Positions in metres.
 *
 * @return Positions on the plane (radians from the top).
 *
 * @since 3.0.0
 */
std::vector<viz::Point> scan_head_plane(const std::vector<Eigen::Vector3f>& positions);

} // namespace mne

#endif // MNE_SCAN_LIVE_DATA_H
