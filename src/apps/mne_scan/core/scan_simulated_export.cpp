//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_simulated_export.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanSimulatedExport: a simulated scanner exporting a real-time fMRI run.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_simulated_export.h"
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <random>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Intensities of an echo-planar BOLD image, as a T2*-weighted scan shows the tissues. */
constexpr float kScalp = 380.f;
constexpr float kGrey = 1000.f;
constexpr float kWhite = 780.f;
constexpr float kCSF = 1350.f;

/** @return The gamma haemodynamic response at @p t seconds after a stimulus (peak after 5 s, unit area). */
double haemodynamic(double t)
{
    if (t <= 0.0) {
        return 0.0;
    }
    // t^5 e^-t / 5!
    return std::pow(t, 5.0) * std::exp(-t) / 120.0;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanSimulatedExport::ScanSimulatedExport(Settings run)
: m_settings(std::move(run))
{
    const auto [nx, ny, nz] = m_settings.shape;
    const auto voxels = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) * static_cast<std::size_t>(nz);
    m_phantom.assign(voxels, 0.f);
    m_weights.assign(voxels, 0.f);
    // A head: an ellipsoid of scalp around the brain, folded cortex of grey matter around white matter, two ventricles
    const double cx = (nx - 1) / 2.0;
    const double cy = (ny - 1) / 2.0;
    const double cz = (nz - 1) / 2.0;
    const double rx = 0.40 * nx;
    const double ry = 0.46 * ny;
    const double rz = 0.47 * nz;
    for (int z = 0; z < nz; ++z) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const double dx = (x - cx) / rx;
                const double dy = (y - cy) / ry;
                const double dz = (z - cz) / rz;
                const double r = std::sqrt(dx * dx + dy * dy + dz * dz);
                const double theta = std::atan2(dy, dx);
                const double phi = std::acos(std::clamp(dz / std::max(r, 1e-9), -1.0, 1.0));
                // Gyri: the depth of the grey matter varies around the brain
                const double folds = 0.07 * std::sin(9.0 * theta) * std::sin(6.0 * phi) + 0.04 * std::sin(17.0 * theta + 3.0 * phi);
                float value = 0.f;
                if (r <= 1.0 && r > 0.86) {
                    value = kScalp;
                } else if (r <= 0.86 && r > 0.70 + folds) {
                    value = kGrey;
                } else if (r <= 0.70 + folds) {
                    value = kWhite;
                    // The lateral ventricles beside the midline
                    for (const double side : {-1.0, 1.0}) {
                        const double vx = (x - (cx + side * 0.09 * nx)) / (0.05 * nx);
                        const double vy = (y - cy) / (0.20 * ny);
                        const double vz = (z - cz) / (0.16 * nz);
                        if (vx * vx + vy * vy + vz * vz <= 1.0) {
                            value = kCSF;
                        }
                    }
                }
                const std::size_t index = static_cast<std::size_t>(x) + static_cast<std::size_t>(nx) * (static_cast<std::size_t>(y) + static_cast<std::size_t>(ny) * static_cast<std::size_t>(z));
                m_phantom[index] = value;
                // The hand areas of both motor cortices answer the task (finger tapping): grey matter near the top,
                // left and right of the midline, the response fading from their centres
                if (value == kGrey) {
                    for (const double side : {-1.0, 1.0}) {
                        const double ax = (x - (cx + side * 0.27 * nx)) / (0.10 * nx);
                        const double ay = (y - (cy + 0.04 * ny)) / (0.12 * ny);
                        const double az = (z - (cz + 0.25 * nz)) / (0.22 * nz);
                        const double d = ax * ax + ay * ay + az * az;
                        if (d <= 1.0) {
                            m_weights[index] = std::max(m_weights[index], static_cast<float>(1.0 - 0.5 * d));
                        }
                    }
                }
            }
        }
    }
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ScanSimulatedExport>> ScanSimulatedExport::start(Settings run)
{
    run.repetition_time = std::max(run.repetition_time, 0.05);
    run.task_block = std::max(run.task_block, run.repetition_time);
    for (int& n : run.shape) {
        n = std::clamp(n, 4, 256);
    }
    bool owns = false;
    std::error_code error;
    if (run.folder.empty()) {
        std::random_device device;
        run.folder = std::filesystem::temp_directory_path(error) / std::format("mne_scan_rtfmri_{:08x}", device());
        owns = true;
    }
    std::filesystem::create_directories(run.folder, error);
    if (error) {
        return engine_error(EngineErrorCode::Source, std::format("cannot create the export folder {}: {}", run.folder.string(), error.message()));
    }
    std::unique_ptr<ScanSimulatedExport> exported(new ScanSimulatedExport(std::move(run)));
    exported->m_ownsFolder = owns;
    if (auto first = exported->write(0); !first) {
        return std::unexpected(first.error());
    }
    exported->m_written.store(1);
    exported->m_thread = std::thread([raw = exported.get()]() { raw->run(); });
    return exported;
}

//=============================================================================================================

ScanSimulatedExport::~ScanSimulatedExport()
{
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }
    if (m_ownsFolder) {
        std::error_code error;
        std::filesystem::remove_all(m_settings.folder, error);
    }
}

//=============================================================================================================

void ScanSimulatedExport::resume()
{
    {
        const std::lock_guard lock(m_mutex);
        if (m_running) {
            return;
        }
        m_running = true;
        m_resumedAt = std::chrono::steady_clock::now();
        m_resumedVolume = m_written.load();
    }
    m_wake.notify_all();
}

//=============================================================================================================

void ScanSimulatedExport::pause()
{
    {
        const std::lock_guard lock(m_mutex);
        m_running = false;
    }
    m_wake.notify_all();
}

//=============================================================================================================

double ScanSimulatedExport::response(double seconds) const
{
    // The blocks (rest first) convolved with the haemodynamic response, in steps of 0.25 s over 30 s
    constexpr double kStep = 0.25;
    double sum = 0.0;
    constexpr int kSteps = 120;
    for (int step = 1; step <= kSteps; ++step) {
        const double lag = step * kStep;
        const double t = seconds - lag;
        const bool task = t >= 0.0 && static_cast<std::int64_t>(std::floor(t / m_settings.task_block)) % 2 == 1;
        sum += task ? haemodynamic(lag) * kStep : 0.0;
    }
    return sum;
}

//=============================================================================================================

std::vector<float> ScanSimulatedExport::volume(std::uint64_t volume) const
{
    std::mt19937 generator(m_settings.seed * 7919U + static_cast<std::uint32_t>(volume));
    std::normal_distribution<float> gaussian(0.f, static_cast<float>(m_settings.noise) * kGrey);
    const auto bold = static_cast<float>(m_settings.activation * response(static_cast<double>(volume) * m_settings.repetition_time));
    std::vector<float> voxels(m_phantom.size());
    for (std::size_t v = 0; v < voxels.size(); ++v) {
        // Magnitude images: the noise of the background is Rician
        const float signal = m_phantom[v] * (1.f + bold * m_weights[v]);
        voxels[v] = std::abs(signal + gaussian(generator));
    }
    return voxels;
}

//=============================================================================================================

bool ScanSimulatedExport::active(int x, int y, int z) const
{
    const auto [nx, ny, nz] = m_settings.shape;
    if (x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz) {
        return false;
    }
    return m_weights[static_cast<std::size_t>(x) + static_cast<std::size_t>(nx) * (static_cast<std::size_t>(y) + static_cast<std::size_t>(ny) * static_cast<std::size_t>(z))] > 0.f;
}

//=============================================================================================================

EngineExpected<void> ScanSimulatedExport::write(std::uint64_t volume) const
{
    const auto [nx, ny, nz] = m_settings.shape;
    const std::vector<float> voxels = this->volume(volume);
    // A Siemens mosaic: the slices tiled row by row into one image, as the scanner exports a volume
    DICOMImage image;
    image.mosaic_images = static_cast<std::uint32_t>(nz);
    const auto tiles = static_cast<int>(image.mosaic_tiles());
    image.rows = static_cast<std::uint16_t>(tiles * ny);
    image.columns = static_cast<std::uint16_t>(tiles * nx);
    image.pixel_spacing = {m_settings.voxel_size[1], m_settings.voxel_size[0]};
    image.slice_thickness = m_settings.voxel_size[2];
    image.image_position = std::array<double, 3>{-0.5 * nx * m_settings.voxel_size[0], -0.5 * ny * m_settings.voxel_size[1], -0.5 * nz * m_settings.voxel_size[2]};
    image.image_orientation = std::array<double, 6>{1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    image.repetition_time = 1000.0 * m_settings.repetition_time;
    image.echo_time = 30.0;
    image.modality = "MR";
    image.image_type = "ORIGINAL\\PRIMARY\\M\\MOSAIC";
    image.series_number = 1;
    image.acquisition_number = static_cast<std::int32_t>(volume + 1);
    image.instance_number = static_cast<std::int32_t>(volume + 1);
    image.acquisition_time = 9.0 * 3600.0 + static_cast<double>(volume) * m_settings.repetition_time;
    image.pixels.assign(std::size_t{image.rows} * image.columns, 0.f);
    for (int z = 0; z < nz; ++z) {
        const int tileRow = z / tiles;
        const int tileColumn = z % tiles;
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const std::size_t row = static_cast<std::size_t>(tileRow) * static_cast<std::size_t>(ny) + static_cast<std::size_t>(y);
                const std::size_t column = static_cast<std::size_t>(tileColumn) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x);
                image.pixels[row * image.columns + column] = voxels[static_cast<std::size_t>(x) + static_cast<std::size_t>(nx) * (static_cast<std::size_t>(y) + static_cast<std::size_t>(ny) * static_cast<std::size_t>(z))];
            }
        }
    }
    // Written under a temporary name and renamed, so the folder watch never sees half a file
    const std::filesystem::path file = m_settings.folder / std::format("bold_{:05}.dcm", volume + 1);
    std::filesystem::path partial = file;
    partial += ".part";
    if (auto written = write_dicom(partial, image); !written) {
        return engine_error(EngineErrorCode::Source, std::format("cannot write {}: {}", partial.string(), written.error().what()));
    }
    std::error_code error;
    std::filesystem::rename(partial, file, error);
    if (error) {
        std::error_code cleanupError;
        std::filesystem::remove(partial, cleanupError);
        return engine_error(EngineErrorCode::Source, std::format("cannot rename {}: {}", partial.string(), error.message()));
    }
    return {};
}

//=============================================================================================================

void ScanSimulatedExport::run()
{
    std::unique_lock lock(m_mutex);
    while (!m_stop) {
        const std::uint64_t next = m_written.load();
        if (m_settings.volumes > 0 && next >= m_settings.volumes) {
            m_wake.wait(lock, [this]() { return m_stop; });
            break;
        }
        if (!m_running) {
            m_wake.wait(lock, [this]() { return m_stop || m_running; });
            continue;
        }
        // Volume n of a run follows the one where it resumed by whole TRs
        const auto due = m_resumedAt + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(static_cast<double>(next - m_resumedVolume + 1) * m_settings.repetition_time));
        if (m_wake.wait_until(lock, due, [this]() { return m_stop || !m_running; })) {
            continue;
        }
        lock.unlock();
        const bool written = write(next).has_value();
        lock.lock();
        if (written) {
            m_written.store(next + 1);
        }
    }
}
