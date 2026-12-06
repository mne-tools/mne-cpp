//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     volume_folder_source.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    VolumeFolderSource: real-time fMRI - the volumes a scanner exports into a folder, as a stream of volumes.
 */

#ifndef ENGINE_VOLUME_FOLDER_SOURCE_H
#define ENGINE_VOLUME_FOLDER_SOURCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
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
 * Watches a folder into which an MR scanner exports the volumes of a real-time fMRI run and delivers each new volume
 * as one sample of a volume signal: channels are voxels (x fastest, then y, then z), the geometry is the volume's
 * shape, voxel size and affine (voxel to scanner RAS millimetres), the rate 1 / TR. It reads DICOM (mne_io's
 * read_dicom(): Siemens mosaics as whole volumes, single slices grouped by series and acquisition number into
 * volumes of their Images in Acquisition, or of slices_per_volume) and NIfTI-1 (.nii, .nii.gz through mne_mri's
 * NIfTIReader, one 3-D volume per file). A thread of its own polls the folder, takes the files in name order,
 * skips hidden and temporary (.tmp, .part) files and reads a file again at the next poll while it is still being
 * written; acquire() waits for the volumes, process() copies them without allocating. The acquisition time of every
 * volume and, for single-slice DICOM, the times of its slices are kept with it (volume_record(), the published
 * result "volume").
 *
 * The files do not live in acq: a folder of files is data at rest read as it grows (D35), so the node reads them with
 * the readers of io and mri, which acq, standard C++ without the data model, does not have.
 *
 * @brief Source node of real-time fMRI: DICOM or NIfTI volumes exported into a folder, one volume per sample.
 *
 * @snippet ex_acq_mri/main.cpp engine_volume_folder_source
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT VolumeFolderSource : public SourceNode
{
public:
    /** @brief The folder, the TR and how the files make volumes. */
    struct Settings
    {
        std::filesystem::path folder{};                /**< The folder the scanner exports into. */
        double repetition_time = 0.0;                  /**< TR in seconds; 0: from the files (DICOM Repetition Time, NIfTI pixdim[4]), else 1 s. */
        std::uint32_t slices_per_volume = 0;           /**< Single-slice DICOM: slices of a volume; 0: their Images in Acquisition. */
        std::chrono::milliseconds poll{50};            /**< How often the folder is listed. */
        std::size_t queue = 16;                        /**< Volumes kept until acquire() takes them; the oldest is lost beyond. */
        std::uint64_t volumes = 0;                     /**< Volumes to deliver, then the end of the stream; 0: until stop(). */
        std::chrono::milliseconds first_volume{10000}; /**< How long open() waits for the first volume, which gives the geometry. */
    };

    /** @brief What is known of one delivered volume. */
    struct VolumeRecord
    {
        std::uint64_t index = 0;                  /**< Sample of the volume, from 0. */
        std::string file{};                       /**< The file, or the first slice's file. */
        std::optional<double> acquisition_time{}; /**< Seconds since midnight, where the files give it. */
        std::vector<double> slice_times{};        /**< Single-slice DICOM: acquisition time of each slice relative to the first, s. */
    };

    //=========================================================================================================
    /**
     * Starts watching the folder and waits for its first volume, whose shape, voxel size, affine and TR the signal
     * takes; later volumes of another shape are skipped and counted as lost.
     *
     * @param[in] settings   Folder, TR, slices, polling.
     *
     * @return The source, or Source (no folder, no volume within first_volume).
     */
    [[nodiscard]] static EngineExpected<std::shared_ptr<VolumeFolderSource>> open(Settings settings);

    ~VolumeFolderSource() override;
    VolumeFolderSource(const VolumeFolderSource&) = delete;
    VolumeFolderSource& operator=(const VolumeFolderSource&) = delete;
    VolumeFolderSource(VolumeFolderSource&&) = delete;
    VolumeFolderSource& operator=(VolumeFolderSource&&) = delete;

    /** @return Type "volume_folder_source", no input, output "out", allocation-free. */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Allocates the block of volumes.
     *
     * @param[in] inputs        None.
     * @param[in] max_samples   Volumes per block.
     *
     * @return The volume signal (SignalGeometryKind::Volume), or ShapeMismatch (inputs given).
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Waits for the next block of volumes.
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Nothing, or Timeout, EndOfStream (after volumes or stop()) or NotPrepared.
     */
    BlockResult acquire(std::chrono::nanoseconds timeout) noexcept override;

    //=========================================================================================================
    /**
     * Waits for the next @p samples volumes, following the reference source of a graph.
     *
     * @param[in] samples   Volumes, at most the prepared block length.
     * @param[in] timeout   Longest wait.
     *
     * @return Nothing, or Timeout, EndOfStream, NotPrepared or InvalidParameter.
     */
    BlockResult acquire_samples(Eigen::Index samples, std::chrono::nanoseconds timeout) noexcept override;

    //=========================================================================================================
    /**
     * Copies the acquired volumes into the output, one column per volume.
     *
     * @param[in] inputs    None.
     * @param[in] outputs   One block.
     *
     * @return Nothing, or NotPrepared.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Keeps the position: a folder cannot be rewound. */
    void reset() noexcept override;

    /** @return Volumes of the acquired block. */
    [[nodiscard]] Eigen::Index acquired_samples() const noexcept MNE_NONBLOCKING override;

    /** @return Sample of its first volume. */
    [[nodiscard]] std::uint64_t acquired_first_sample() const noexcept MNE_NONBLOCKING override;

    /** @return Volumes lost: skipped for another shape, unreadable, or dropped from a full queue. */
    [[nodiscard]] std::uint64_t lost_samples() const noexcept override;

    /** @return One result, "volume" (ResultKind::Other): the newest volume delivered. */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "volume".
     *
     * @return name, kind, version (volumes delivered), sample, file, acquisition_time and slices, or UnknownData.
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * @param[in] index   Sample of a delivered volume.
     *
     * @return What is known of it, or nothing if it was not delivered.
     */
    [[nodiscard]] std::optional<VolumeRecord> volume_record(std::uint64_t index) const;

    /** @return The geometry of the volumes. */
    [[nodiscard]] const SignalGeometry& geometry() const noexcept;

    /** @return The TR in seconds the signal has. */
    [[nodiscard]] double repetition_time() const noexcept;

    /** Ends the stream: acquire() returns EndOfStream once the volumes already read are delivered. */
    void stop();

private:
    explicit VolumeFolderSource(Settings settings);

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_VOLUME_FOLDER_SOURCE_H
