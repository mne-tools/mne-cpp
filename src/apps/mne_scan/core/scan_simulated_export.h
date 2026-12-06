//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_simulated_export.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanSimulatedExport: the export of a simulated MR scanner for real-time fMRI - BOLD volumes of a block
 *           design written as DICOM mosaics into a folder at the TR, which a volume_folder_source of the setup reads.
 *
 * Where it lives: a real-time fMRI run reaches MNE Scan as files a scanner exports into a folder, and the
 * volume_folder_source reads them as data at rest (D35). A simulation therefore has to write files at the TR, as the
 * scanner would. mne_acq cannot (standard C++ without the data model and its writers, live streams in memory), and a
 * test or example helper would not let the preset run out of the box. The simulated export plays the role of the
 * scanner for the acquisition service, the way the service opens devices for the other presets: it belongs to the
 * service of MNE Scan (mne_scan_core), writes through mne_io's write_dicom() and is started for a setup whose
 * volume_folder_source asks for it ("simulated_export").
 */

#ifndef MNE_SCAN_SIMULATED_EXPORT_H
#define MNE_SCAN_SIMULATED_EXPORT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A simulated MR scanner exporting a real-time fMRI run: a head phantom (scalp, grey and white matter,
 * ventricles) whose motor cortices answer a block design (rest, then task, alternating) with a BOLD response (the
 * blocks convolved with a gamma haemodynamic response), with noise, written as Siemens DICOM mosaics into a folder of
 * its own, one volume per TR while it runs.
 *
 * @since 3.0.0
 */
class ScanSimulatedExport
{
public:
    /** @brief The run. */
    struct Settings
    {
        double repetition_time = 2.0;                    /**< TR in s. */
        double task_block = 20.0;                        /**< Seconds of rest, then of task, alternating. */
        std::array<int, 3> shape{48, 48, 20};            /**< Voxels in x, y and slices. */
        std::array<double, 3> voxel_size{4.0, 4.0, 5.0}; /**< mm. */
        double activation = 0.04;                        /**< BOLD change of the active voxels during the task, a fraction. */
        double noise = 0.008;                            /**< Noise, a fraction of the grey matter signal. */
        std::uint32_t seed = 0;                          /**< Equal seeds give equal runs. */
        std::uint64_t volumes = 0;                       /**< Volumes of the run; 0 until it is destroyed. */
        std::filesystem::path folder{};                  /**< The export folder; empty for a new temporary one, removed afterwards. */
    };

    //=========================================================================================================
    /**
     * Creates the folder and writes the first volume, so a volume_folder_source opening on the folder finds the
     * geometry at once; the next volumes follow resume().
     *
     * @param[in] run   The run.
     *
     * @return The export, or Source if the folder or the first volume cannot be written.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static EngineExpected<std::unique_ptr<ScanSimulatedExport>> start(Settings run);

    //=========================================================================================================
    /**
     * Stops writing and removes the folder if it made it.
     *
     * @since 3.0.0
     */
    ~ScanSimulatedExport();

    ScanSimulatedExport(const ScanSimulatedExport&) = delete;
    ScanSimulatedExport& operator=(const ScanSimulatedExport&) = delete;
    ScanSimulatedExport(ScanSimulatedExport&&) = delete;
    ScanSimulatedExport& operator=(ScanSimulatedExport&&) = delete;

    //=========================================================================================================
    /**
     * Writes a volume every TR from now on, as a scanner does while it acquires.
     *
     * @since 3.0.0
     */
    void resume();

    //=========================================================================================================
    /**
     * Stops writing until resume(), as a scanner between two runs.
     *
     * @since 3.0.0
     */
    void pause();

    /** @return The folder the volumes are written to. @since 3.0.0 */
    [[nodiscard]] const std::filesystem::path& folder() const
    {
        return m_settings.folder;
    }

    /** @return The run. @since 3.0.0 */
    [[nodiscard]] const Settings& settings() const
    {
        return m_settings;
    }

    /** @return Volumes written so far. @since 3.0.0 */
    [[nodiscard]] std::uint64_t written() const
    {
        return m_written.load();
    }

    //=========================================================================================================
    /**
     * @param[in] seconds   Time from the start of the run.
     *
     * @return The BOLD response of the active voxels at that time, from 0 (rest) to about 1 (task), the blocks
     *         convolved with a gamma haemodynamic response peaking after 5 s.
     *
     * @since 3.0.0
     */
    [[nodiscard]] double response(double seconds) const;

    //=========================================================================================================
    /**
     * @param[in] volume    A volume of the run.
     *
     * @return Its voxels, x fastest, then y, then the slice, as written.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<float> volume(std::uint64_t volume) const;

    //=========================================================================================================
    /**
     * @param[in] x     Voxel along x.
     * @param[in] y     Voxel along y.
     * @param[in] z     Slice.
     *
     * @return Whether the voxel answers the task.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool active(int x, int y, int z) const;

private:
    explicit ScanSimulatedExport(Settings run);

    [[nodiscard]] EngineExpected<void> write(std::uint64_t volume) const;
    void run();

    Settings m_settings;
    bool m_ownsFolder = false;
    std::vector<float> m_phantom;
    std::vector<float> m_weights;
    std::atomic<std::uint64_t> m_written{0};
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_running = false;
    bool m_stop = false;
    std::chrono::steady_clock::time_point m_resumedAt{};
    std::uint64_t m_resumedVolume = 0;
    std::thread m_thread;
};

} // namespace mne

#endif // MNE_SCAN_SIMULATED_EXPORT_H
