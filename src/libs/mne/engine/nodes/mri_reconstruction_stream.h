//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mri_reconstruction_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MRIReconstructionStream: MR images reconstructed line by line from a live k-space stream, with a trajectory check.
 */

#ifndef ENGINE_MRI_RECONSTRUCTION_STREAM_H
#define ENGINE_MRI_RECONSTRUCTION_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/latest_value.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/math/matrix.h>
#include <mne/mri/kspace_reconstruction.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief An image reconstructed from k-space: magnitude and complex image, which image of the stream and how complete.
 *
 * Both matrices own their pixels in column-major order. Index them as [y, x], with the phase-encode coordinate
 * first and the readout coordinate second. A frame read by latest() is independent of subsequent publications.
 *
 * @snippet ex_acq_mri/main.cpp engine_mri_reconstruction
 *
 * @since 3.0.0
 */
struct MRIImageFrame
{
    Matrix<double> magnitude{};           /**< Coil-combined magnitude (root of the sum of squares), ny rows (y) by nx columns (x). */
    Matrix<std::complex<double>> image{}; /**< Complex image of the first coil, ny by nx. */
    std::uint64_t frame = 0;              /**< Image of the stream, from 0 (the readouts' repetition). */
    std::ptrdiff_t lines = 0;             /**< Lines in the image so far. */
    bool complete = false;                /**< Whether its last line has arrived. */
};

//=============================================================================================================
/**
 * Reconstructs MR images from a k-space signal as StreamSource delivers it (mne_acq's MRReadoutDecoder: the real and
 * imaginary part of every coil, then the trajectory of every sample). Samples are collected into the line of their
 * readout at their declared kx; a complete readout is transformed along the readout and added to the image at its ky
 * (KSpaceReconstruction of mne_mri: a radix-2 FFT for power-of-two matrices, no allocation per line), and the image
 * is published into a latest-value slot ("image", ResultKind::ImageFrame): after every line when publish_every_line
 * is set, else when the readout flagged as the last of its image arrives. The readout flagged as the first of an image
 * starts the next one. Every readout's trajectory is checked: the declared k must lie on the Cartesian grid and the
 * k the gradient monitor measured must agree with it within trajectory_tolerance (in cycles per field of view);
 * trajectory_check() counts the lines that pass and fail. Images come at the rate of the readouts' images, not of the
 * samples, so the node has no output port; frame_geometry() is the ImageFrame geometry of the published images.
 *
 * @brief Node: MR images reconstructed line by line from live k-space, published as the latest frame, with a trajectory check.
 *
 * @snippet ex_acq_mri/main.cpp engine_mri_reconstruction
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT MRIReconstructionStream : public Node
{
public:
    static constexpr std::ptrdiff_t trajectory_rows = 10; /**< Rows after the coils: kx, ky, kz, measured kx, ky, kz, readout, sample, samples, flags. */

    /** @brief When images are published and how close the trajectory must be. */
    struct Settings
    {
        bool publish_every_line = true;     /**< Publish after every line (a growing image), not only complete images. */
        double trajectory_tolerance = 1e-3; /**< Largest deviation of the trajectory in cycles per field of view. */
    };

    /** @brief Readouts whose trajectory passed and failed the check. */
    struct TrajectoryCheck
    {
        std::uint64_t lines_verified = 0; /**< Lines within the tolerance. */
        std::uint64_t lines_failed = 0;   /**< Lines off the grid or off their declaration. */
        double largest_error = 0.0;       /**< Largest deviation seen, in cycles per field of view. */
    };

    /** A reconstruction that publishes after every line, with a trajectory tolerance of 1e-3. */
    MRIReconstructionStream();

    //=========================================================================================================
    /**
     * @param[in] settings   Publication and trajectory tolerance.
     */
    explicit MRIReconstructionStream(Settings settings);

    /** @return Type "mri_reconstruction_stream", input "in", no output; process() allocates nothing. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Allocates the reconstruction, the line buffer and the latest-value slot.
     *
     * @param[in] inputs        One k-space signal (SignalGeometryKind::KSpace) of 2 rows per coil plus trajectory_rows.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not k-space, rows that are no coils plus trajectory).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, std::ptrdiff_t max_samples) override;

    //=========================================================================================================
    /**
     * Collects the block's samples into their lines, adds complete lines to the image and publishes it.
     *
     * @param[in] inputs    One k-space block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Forgets the image and the line being collected; keeps the trajectory counts. */
    void reset() noexcept override;

    //=========================================================================================================
    /**
     * @return The live parameters: publish_every_line and trajectory_tolerance (both immediate); the descriptions
     *         NodeRegistry gives for "mri_reconstruction_stream".
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "publish_every_line" or "trajectory_tolerance".
     *
     * @return The value set last, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * @param[in] id      "publish_every_line" or "trajectory_tolerance".
     * @param[in] value   The new value.
     *
     * @return The change, nullptr before prepare(), or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    /** @return One result, "image" (ResultKind::ImageFrame). */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "image".
     *
     * @return name, kind, version, sample, frame, lines, complete, the matrix and the trajectory check, or UnknownData.
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * Reads the image the node published last, on any thread while the graph runs.
     *
     * @param[out] frame   Receives the image.
     *
     * @return The version of the publication, or 0 before the first.
     */
    std::uint64_t latest(MRIImageFrame& frame) const;

    /** @return The geometry of the published images (SignalGeometryKind::ImageFrame, nx by ny), after prepare(). */
    [[nodiscard]] const SignalGeometry& frame_geometry() const noexcept;

    /** @return The trajectory check so far; any thread. */
    [[nodiscard]] TrajectoryCheck trajectory_check() const noexcept;

    /** @return The settings. */
    [[nodiscard]] const Settings& settings() const noexcept;

private:
    void start_line() noexcept MNE_NONBLOCKING;
    void finish_line(const double* column, std::uint64_t sample) noexcept MNE_NONBLOCKING;
    void publish(std::uint64_t sample, bool complete) noexcept MNE_NONBLOCKING;
    BlockResult collect(const BlockView& block) noexcept MNE_NONBLOCKING;

    Settings m_settings;                                     /**< Control side; the real-time side reads the copies below. */
    bool m_publishEveryLine = true;                          /**< Real-time side. */
    double m_tolerance = 1e-3;                               /**< Real-time side. */
    std::ptrdiff_t m_coils = 0;                              /**< Receive coils. */
    std::ptrdiff_t m_rows = 0;                               /**< Rows of the input. */
    KSpaceReconstruction m_reconstruction;                   /**< The image being built (mne_mri). */
    std::vector<std::complex<double>> m_line;                /**< The readout being collected, coil after coil. */
    std::ptrdiff_t m_lineSamples = 0;                        /**< Samples collected into m_line. */
    double m_lineError = 0.0;                                /**< Largest trajectory deviation of the readout. */
    std::uint64_t m_frame = 0;                               /**< Image of the stream. */
    bool m_frameDone = false;                                /**< The last image was complete: the next line starts a new one. */
    SignalGeometry m_frameGeometry;                          /**< ImageFrame geometry of the published images. */
    std::unique_ptr<LatestValue<MRIImageFrame>> m_published; /**< The latest-value slot; allocated by prepare(). */
    std::atomic<std::uint64_t> m_linesVerified{0};           /**< Trajectory check. */
    std::atomic<std::uint64_t> m_linesFailed{0};             /**< Trajectory check. */
    std::atomic<double> m_largestError{0.0};                 /**< Trajectory check. */
};

} // namespace mne

#endif // ENGINE_MRI_RECONSTRUCTION_STREAM_H
