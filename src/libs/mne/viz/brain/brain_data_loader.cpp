//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_data_loader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Loader implementations for FreeSurfer / MNE source-space, BEM and FIFF inputs feeding the mne_viz_qt scene.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_data_loader.h"

#include "brainsurface.h"
#include "sensorfieldmapper.h"
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/dig_point_set.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <vector>

using namespace mne;

namespace
{

// Moves a helmet into head coordinates; normals turn with the inverse transpose
void transformHelmet(mne::BEMSurface& helmet, const Eigen::Matrix4f& devHead)
{
    const Eigen::Matrix3f normalMat = devHead.topLeftCorner<3, 3>().inverse().transpose();
    for (int i = 0; i < helmet.rr.rows(); ++i) {
        const Eigen::Vector4f p = devHead * Eigen::Vector3f(helmet.rr.row(i).transpose()).homogeneous();
        helmet.rr.row(i) = (p.head<3>() / p.w()).transpose();
        helmet.nn.row(i) = (normalMat * Eigen::Vector3f(helmet.nn.row(i).transpose())).normalized().transpose();
    }
}

} // namespace

namespace mne::viz
{

//=============================================================================================================
// STATIC METHODS
//=============================================================================================================

BrainDataLoader::SensorLoadResult BrainDataLoader::loadSensors(const std::filesystem::path& fifPath,
                                                               const std::filesystem::path& megHelmetOverridePath)
{
    SensorLoadResult result;

    std::error_code error;
    if (!std::filesystem::exists(fifPath, error))
        return result;

    Info info;
    DigPointSet digSet;
    FIFFStream stream(fifPath);

    if (stream.open()) {
        std::shared_ptr<FIFFDirNode> tree = stream.dirtree();
        std::shared_ptr<FIFFDirNode> nodeInfo;
        if (stream.read_meas_info(tree, info, nodeInfo)) {
            result.hasInfo = !info.empty();
        }
    }

    if (result.hasInfo) {
        result.info = info;

        // Prepare Device->Head transformation
        Eigen::Matrix4f devHead = Eigen::Matrix4f::Identity();
        bool hasDevHead = false;
        if (!info.dev_head_t.empty() &&
            info.dev_head_t.from == FIFFV_COORD_DEVICE &&
            info.dev_head_t.to == FIFFV_COORD_HEAD &&
            !info.dev_head_t.trans.isIdentity()) {
            hasDevHead = true;
            devHead = info.dev_head_t.trans;
        }

        result.devHeadTrans = devHead;
        result.hasDevHead = hasDevHead;
        // With a device to head transform (an identity one included) the MEG sensors are in head coordinates
        const bool devToHead = info.dev_head_t.from == FIFFV_COORD_DEVICE && info.dev_head_t.to == FIFFV_COORD_HEAD;
        result.megFrame = devToHead ? FIFFV_COORD_HEAD : FIFFV_COORD_DEVICE;
        const auto eeg = std::ranges::find_if(info.chs, [](const ChannelInfo& ch) { return ch.kind == FIFFV_EEG_CH; });
        if (eeg != info.chs.end()) {
            result.eegFrame = eeg->coord_frame;
        }

        for (const auto& ch : info.chs) {
            if (ch.kind == FIFFV_MEG_CH) {
                BrainDataLoader::SensorPlacement sensor;
                sensor.name = ch.ch_name;
                sensor.position = ch.chpos.r0;
                sensor.orientation.topLeftCorner<3, 3>() = ch.coil_trans.topLeftCorner<3, 3>();
                if (hasDevHead) {
                    const Eigen::Vector4f p = devHead * ch.chpos.r0.homogeneous();
                    sensor.position = p.head<3>() / p.w();
                    sensor.orientation.topLeftCorner<3, 3>() = devHead.topLeftCorner<3, 3>() * sensor.orientation.topLeftCorner<3, 3>();
                }

                if (ch.unit == FIFF_UNIT_T_M) {
                    result.megGrad.push_back(std::move(sensor));
                } else {
                    result.megMag.push_back(std::move(sensor));
                }
            } else if (ch.kind == FIFFV_EEG_CH) {
                result.eeg.push_back({ch.ch_name, ch.chpos.r0, Eigen::Matrix4f::Identity()});
            }
        }

        // ── MEG helmet surface ──────────────────────────────────────
        if (!result.megGrad.empty() || !result.megMag.empty()) {
            auto pickHelmetFile = [&info]() -> std::filesystem::path {
                int coilType = -1;
                int nMeg = 0;
                for (const auto& ch : info.chs) {
                    if (ch.kind == FIFFV_MEG_CH) {
                        coilType = ch.chpos.coil_type & 0xFFFF;
                        ++nMeg;
                    }
                }

                std::string fileName = "306m.fif";
                if (coilType == FIFFV_COIL_BABY_GRAD) {
                    fileName = "BabySQUID.fif";
                } else if (coilType == FIFFV_COIL_NM_122) {
                    fileName = "122m.fif";
                } else if (coilType == FIFFV_COIL_CTF_GRAD) {
                    fileName = "CTF_275.fif";
                } else if (coilType == FIFFV_COIL_KIT_GRAD) {
                    fileName = "KIT.fif";
                } else if (coilType == FIFFV_COIL_MAGNES_MAG || coilType == FIFFV_COIL_MAGNES_GRAD) {
                    fileName = (nMeg > 150) ? "Magnes_3600wh.fif" : "Magnes_2500wh.fif";
                } else if (coilType / 1000 == 3) {
                    fileName = "306m.fif";
                }

                // Beside the programs, also of an app bundle in the build tree (resource_path())
                return mne::resource_path("general/sensorSurfaces/" + fileName);
            };

            const auto fileExists = [](const std::filesystem::path& path) {
                std::error_code existsError;
                return !path.empty() && std::filesystem::exists(path, existsError);
            };

            std::filesystem::path helmetPath;
            if (!megHelmetOverridePath.empty()) {
                helmetPath = megHelmetOverridePath;
                if (!fileExists(helmetPath)) {
                    mne::Log::warning("MEG helmet override file not found: {} - falling back to auto selection.", mne::utf8_from_path(helmetPath));
                    helmetPath.clear();
                }
            }

            if (helmetPath.empty()) {
                helmetPath = pickHelmetFile();
#ifdef __EMSCRIPTEN__
                // WASM: the executable directory may not resolve correctly.
                // Try the preloaded virtual FS path directly.
                if (!fileExists(helmetPath)) {
                    std::filesystem::path fn = helmetPath.filename();
                    if (fn.empty())
                        fn = "306m.fif";
                    helmetPath = std::filesystem::path("/resources/general/sensorSurfaces") / fn;
                }
#endif
            }

            if (!fileExists(helmetPath)) {
                const std::filesystem::path fallback = mne::resource_path("general/sensorSurfaces/306m.fif");
                if (fileExists(fallback)) {
                    helmetPath = fallback;
                }
            }

#ifdef __EMSCRIPTEN__
            // WASM fallback: sensor surfaces are preloaded into the
            // Emscripten virtual FS at /resources/general/sensorSurfaces/.
            // The executable directory may not resolve the /../ correctly.
            if (!fileExists(helmetPath)) {
                std::filesystem::path fn = helmetPath.filename();
                if (fn.empty())
                    fn = "306m.fif";
                const std::filesystem::path wasmFallback = std::filesystem::path("/resources/general/sensorSurfaces") / fn;
                if (fileExists(wasmFallback)) {
                    helmetPath = wasmFallback;
                }
            }
#endif

            if (!fileExists(helmetPath)) {
                mne::Log::warning("MEG helmet surface file not found. Checked: {}", mne::utf8_from_path(helmetPath));
            } else {
                BEMSurfaceSet helmetBem(helmetPath);
                if (helmetBem.size() > 0) {
                    BEMSurface helmetSurf = helmetBem[0];
                    if (helmetSurf.nn.rows() != helmetSurf.rr.rows()) {
                        helmetSurf.nn = mne::FreeSurferSurface::compute_normals(Eigen::MatrixX3f(helmetSurf.rr), Eigen::MatrixX3i(helmetSurf.itris));
                    }

                    if (hasDevHead) {
                        transformHelmet(helmetSurf, devHead);
                    }

                    auto helmetSurface = std::make_shared<BrainSurface>();
                    helmetSurface->fromBemSurface(helmetSurf, Color{0, 0, 77, 200}, SensorFieldMapper::kMinFieldVertices);
                    helmetSurface->setVisible(true);
                    result.helmetSurface = helmetSurface;
                } else {
                    mne::Log::warning("BrainDataLoader::loadSensors: helmetBem[0] has 0 verts/tris!");
                }
            }
        }
    }

    // ── Digitizer points ────────────────────────────────────────────
    if (result.hasInfo && info.dig.size() > 0) {
        result.digitizerPoints = info.dig;
        result.hasDigitizer = true;
    } else if (!result.hasInfo) {
        if (auto dig = read_dig_fif(fifPath); dig && !dig->empty()) {
            result.digitizerPoints = std::move(*dig);
            result.hasDigitizer = true;
        }
    }

    return result;
}

//=============================================================================================================

std::shared_ptr<BrainSurface> BrainDataLoader::loadHelmetSurface(
    const std::filesystem::path& helmetFilePath,
    const Eigen::Matrix4f& devHeadTrans,
    bool applyTrans)
{
    std::error_code error;
    if (!std::filesystem::exists(helmetFilePath, error)) {
        mne::Log::warning("BrainDataLoader::loadHelmetSurface: file not found: {}", mne::utf8_from_path(helmetFilePath));
        return nullptr;
    }

    BEMSurfaceSet helmetBem(helmetFilePath);
    if (helmetBem.size() == 0) {
        mne::Log::warning("BrainDataLoader::loadHelmetSurface: no BEM surfaces in {}", mne::utf8_from_path(helmetFilePath));
        return nullptr;
    }

    BEMSurface helmetSurf = helmetBem[0];

    if (helmetSurf.nn.rows() != helmetSurf.rr.rows()) {
        helmetSurf.nn = mne::FreeSurferSurface::compute_normals(Eigen::MatrixX3f(helmetSurf.rr), Eigen::MatrixX3i(helmetSurf.itris));
    }

    if (applyTrans) {
        transformHelmet(helmetSurf, devHeadTrans);
    }

    auto surface = std::make_shared<BrainSurface>();
    surface->fromBemSurface(helmetSurf, Color{0, 0, 77, 200}, SensorFieldMapper::kMinFieldVertices);
    surface->setVisible(true);

    return surface;
}

//=============================================================================================================

Dipole BrainDataLoader::loadDipoles(const std::filesystem::path& dipPath)
{
    Dipole ecdSet = Dipole::read_dipoles_dip(dipPath);
    if (ecdSet.size() == 0) {
        mne::Log::warning("BrainDataLoader: Failed to load dipoles from {}", mne::utf8_from_path(dipPath));
    }
    return ecdSet;
}

//=============================================================================================================

SourceSpaces BrainDataLoader::loadSourceSpace(const std::filesystem::path& fwdPath)
{
    auto srcSpace = SourceSpaces::read(fwdPath);
    if (!srcSpace) {
        mne::Log::warning("BrainDataLoader: {}", srcSpace.error().what());
        return {};
    }
    return std::move(*srcSpace);
}

//=============================================================================================================

bool BrainDataLoader::loadHeadToMriTransform(const std::filesystem::path& transPath,
                                             mne::Transform& trans)
{
    // A file may hold several transforms (e.g. all-trans.fif: device -> head and MRI -> head)
    const auto read = mne::read_trans(transPath, FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    if (!read) {
        mne::Log::warning("BrainDataLoader: {}", read.error().what());
        return false;
    }
    trans = *read;
    return true;
}

//=============================================================================================================

Evoked BrainDataLoader::loadEvoked(const std::filesystem::path& evokedPath, int aveIndex)
{
    std::error_code error;
    if (!std::filesystem::exists(evokedPath, error)) {
        mne::Log::warning("BrainDataLoader: Sensor evoked file not found: {}", mne::utf8_from_path(evokedPath));
        return {};
    }

    Evoked evoked = read_evoked(evokedPath, aveIndex).value();
    if (evoked.empty()) {
        mne::Log::warning("BrainDataLoader: Failed to read evoked data from {}", mne::utf8_from_path(evokedPath));
    }
    return evoked;
}

//=============================================================================================================

std::vector<std::string> BrainDataLoader::probeEvokedSets(const std::filesystem::path& evokedPath)
{
    std::vector<std::string> result;
    std::error_code error;
    if (!std::filesystem::exists(evokedPath, error)) {
        return result;
    }

    const auto read = read_evokeds(evokedPath);
    if (!read) {
        return result;
    }
    const EvokedSet& evokedSet = *read;
    for (int i = 0; i < std::ssize(evokedSet.evoked); ++i) {
        const auto& ev = evokedSet.evoked.at(i);
        result.push_back(std::format("{}: {} ({}, nave={})",
                                     i,
                                     ev.comment.empty() ? std::format("Set {}", i) : ev.comment,
                                     ev.aspectKindToString(),
                                     ev.nave));
    }
    return result;
}

} // namespace mne::viz
