//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_data_loader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Static helpers for loading sensors, helmets, dipoles, source spaces and evoked data for the brain view.
 *
 * BrainDataLoader is a thin facade over @c mne_fs and @c mne_fwd readers
 * that turns raw files (FreeSurferSurface, FreeSurferAnnotation, SourceSpaces,
 * BEMSurface, FIFF digitizer / sensor blocks) into the in-memory
 * objects that the brain view and its tree model expect (sensors as
 * plain placements, helmets as @ref mne::viz::BrainSurface). It exists so GUI code can populate the 3-D scene without
 * knowing the FreeSurfer / MNE file-format conventions (subject
 * directory layout, hemisphere suffixes, surface-RAS vs head
 * coordinate frames, ...).
 *
 * All methods are stateless and may be called from worker threads;
 * they return shared pointers to the produced data structures and do
 * not touch the Qt RHI or any GUI state.
 */

#ifndef VIZ_BRAIN_DATA_LOADER_H
#define VIZ_BRAIN_DATA_LOADER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/core/info.h>
#include <mne/core/evoked.h>
#include <mne/core/transform.h>
#include <mne/core/dig_point_set.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/dipole_fit/dipole.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz
{
class BrainSurface;
} // namespace mne::viz

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @class BrainDataLoader
 * @brief Pure I/O helpers that load MNE data files and return results.
 *
 * These static methods have zero coupling to the widget layer.  BrainView
 * calls them to obtain data and then wires the results into its own model /
 * surface map / member state.
 *
 * @snippet ex_disp3d_scene/main.cpp data_loader_usage
 */
class VIZSHARED_EXPORT BrainDataLoader
{
public:
    BrainDataLoader() = delete; // all-static class

    // ── Result structs ────────────────────────────────────────────────

    /**
     * @brief Return value bundling loaded sensor geometry, labels, and channel-to-sensor mapping.
     *
     * Result of reading a FIF file for sensor information.
     */
    /**
     * @brief Name, position and coil orientation of one sensor.
     */
    struct SensorPlacement
    {
        std::string name;                                          ///< Channel name.
        Eigen::Vector3f position = Eigen::Vector3f::Zero();        ///< Position in head coordinates when a device-to-head transform exists.
        Eigen::Matrix4f orientation = Eigen::Matrix4f::Identity(); ///< Coil orientation (rotation only).
    };

    /**
     * @brief Return value bundling loaded sensor geometry, labels, and channel-to-sensor mapping.
     *
     * Result of reading a FIF file for sensor information.
     */
    struct SensorLoadResult
    {
        bool hasInfo = false;
        bool hasDigitizer = false;

        mne::Info info;                       ///< Channel / dig info
        std::vector<SensorPlacement> megGrad; ///< MEG gradiometers.
        std::vector<SensorPlacement> megMag;  ///< MEG magnetometers.
        std::vector<SensorPlacement> eeg;     ///< EEG electrodes.
        mne::DigPointSet digitizerPoints;

        std::shared_ptr<BrainSurface> helmetSurface; ///< May be null

        Eigen::Matrix4f devHeadTrans = Eigen::Matrix4f::Identity(); ///< Device→Head transform (identity if absent)
        bool hasDevHead = false;                                    ///< Whether a valid dev→head transform was found
    };

    // ── Static I/O methods ────────────────────────────────────────────

    /**
     * Load sensor channels, digitizer points and MEG helmet from a FIF file.
     *
     * @param[in] fifPath               Path to the FIF file.
     * @param[in] megHelmetOverridePath  Optional override for the helmet surface file.
     * @return Populated SensorLoadResult.
     */
    static SensorLoadResult loadSensors(const std::filesystem::path& fifPath,
                                        const std::filesystem::path& megHelmetOverridePath = {});

    /**
     * Load a standalone MEG helmet surface from a BEM FIF file.
     *
     * @param[in] helmetFilePath   Path to the helmet BEM FIF file.
     * @param[in] devHeadTrans     Device-to-Head transformation matrix (identity if none).
     * @param[in] applyTrans       Whether to apply the dev→head transform.
     * @return Shared pointer to the loaded BrainSurface, or nullptr on failure.
     */
    static std::shared_ptr<BrainSurface> loadHelmetSurface(
        const std::filesystem::path& helmetFilePath,
        const Eigen::Matrix4f& devHeadTrans = Eigen::Matrix4f::Identity(),
        bool applyTrans = false);

    /**
     * Load dipole set from a .dip file.
     *
     * @param[in] dipPath  Path to the dipole file.
     * @return The loaded Dipole (may be empty on failure).
     */
    static mne::Dipole loadDipoles(const std::filesystem::path& dipPath);

    /**
     * Load source space from a forward-solution FIF file.
     *
     * @param[in] fwdPath  Path to the FIF file with source space.
     * @return The loaded source space (may be empty on failure).
     */
    static mne::SourceSpaces loadSourceSpace(const std::filesystem::path& fwdPath);

    /**
     * Load the Head ↔ MRI transformation from a FIF file and normalise it
     * to Head → MRI orientation. Other transforms in the file are ignored.
     *
     * @param[in] transPath  Path to the FIF file.
     * @param[out] trans     The resulting transform (Head → MRI).
     * @return true on success; false if the file holds no Head ↔ MRI transform.
     */
    static bool loadHeadToMriTransform(const std::filesystem::path& transPath,
                                       mne::Transform& trans);

    /**
     * Load an Evoked from a FIF file.
     *
     * @param[in] evokedPath  Path to the FIF file.
     * @param[in] aveIndex    Set index to load.
     * @return The loaded Evoked (may be empty on failure).
     */
    static mne::Evoked loadEvoked(const std::filesystem::path& evokedPath, int aveIndex = 0);

    /**
     * Probe a FIF file for the available evoked data sets.
     *
     * @param[in] evokedPath  Path to the FIF file.
     * @return List of human-readable labels for each set.
     */
    static std::vector<std::string> probeEvokedSets(const std::filesystem::path& evokedPath);
};

} // namespace mne::viz

#endif // VIZ_BRAIN_DATA_LOADER_H
