//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     volume_folder_source.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    VolumeFolderSource definitions: the folder watch, DICOM slices and mosaics, NIfTI volumes.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "volume_folder_source.h"

#include <mne/io/dicom/dicom_file.h>
#include <mne/mri/mri_volume.h>
#include <mne/mri/nifti_reader.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** A volume read from the folder, with what the signal needs to know of it. */
struct LoadedVolume
{
    std::vector<float> voxels;
    VolumeFolderSource::VolumeRecord record;
    std::array<std::uint32_t, 3> shape{};
    std::array<double, 3> voxel_size{};
    std::array<double, 16> affine{};
    double repetition_time = 0.0;
};

bool ends_with(const std::string& text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool is_nifti(const std::string& name)
{
    return ends_with(name, ".nii") || ends_with(name, ".nii.gz");
}

/** pixdim[4] of a NIfTI-1 header in seconds (xyzt_units), 0 if unknown or compressed. */
double nifti_repetition_time(const std::filesystem::path& path)
{
    if (!ends_with(path.filename().string(), ".nii")) {
        return 0.0;
    }
    std::ifstream file(path, std::ios::binary);
    std::array<char, 348> header{};
    if (!file.read(header.data(), header.size())) {
        return 0.0;
    }
    float pixdim4 = 0.0F;
    std::memcpy(&pixdim4, header.data() + 76 + 4 * 4, sizeof(float));
    const auto units = static_cast<unsigned char>(header[123]) & 0x38U;
    const double scale = units == 16U ? 1e-3 : (units == 24U ? 1e-6 : 1.0);
    return pixdim4 > 0.0F ? static_cast<double>(pixdim4) * scale : 0.0;
}

/** A volume of a NIfTI-1 file; nullopt while it cannot be read. */
std::optional<LoadedVolume> load_nifti(const std::filesystem::path& path)
{
    MRIVolume volume;
    if (!NIfTIReader::read(path.string(), volume) || volume.depth <= 0) {
        return std::nullopt;
    }
    LoadedVolume loaded;
    loaded.voxels = volume.voxelDataAsFloat();
    loaded.shape = {static_cast<std::uint32_t>(volume.width), static_cast<std::uint32_t>(volume.height), static_cast<std::uint32_t>(volume.depth)};
    loaded.voxel_size = {volume.xsize, volume.ysize, volume.zsize};
    const Matrix4f vox2ras = volume.computeVox2Ras();
    for (Index r = 0; r < 4; ++r) {
        for (Index c = 0; c < 4; ++c) {
            // The transform is in metres; the geometry in millimetres
            loaded.affine[static_cast<std::size_t>(4 * r + c)] = r < 3 ? 1e3 * static_cast<double>(vox2ras(r, c)) : static_cast<double>(vox2ras(r, c));
        }
    }
    loaded.repetition_time = nifti_repetition_time(path);
    loaded.record.file = path.filename().string();
    return loaded;
}

/** A volume of a DICOM mosaic or multi-frame image. */
LoadedVolume volume_of(const DICOMImage& image, const std::string& file)
{
    LoadedVolume loaded;
    loaded.voxels = image.voxels();
    loaded.shape = {image.slice_columns(), image.slice_rows(), image.slice_count()};
    const double spacing = image.spacing_between_slices > 0.0 ? image.spacing_between_slices : image.slice_thickness;
    loaded.voxel_size = {image.pixel_spacing[1], image.pixel_spacing[0], spacing};
    loaded.affine = image.affine();
    loaded.repetition_time = image.repetition_time * 1e-3;
    loaded.record.file = file;
    loaded.record.acquisition_time = image.acquisition_time;
    return loaded;
}

/** A volume of single-slice DICOM images: sorted along their normal, spaced by their positions. */
LoadedVolume volume_of(std::vector<std::pair<DICOMImage, std::string>> slices)
{
    const auto along = [](const DICOMImage& image) {
        const std::array<double, 6> o = image.image_orientation.value_or(std::array<double, 6>{1.0, 0.0, 0.0, 0.0, 1.0, 0.0});
        const std::array<double, 3> normal{o[1] * o[5] - o[2] * o[4], o[2] * o[3] - o[0] * o[5], o[0] * o[4] - o[1] * o[3]};
        const std::array<double, 3> p = image.image_position.value_or(std::array<double, 3>{0.0, 0.0, 0.0});
        return image.image_position ? normal[0] * p[0] + normal[1] * p[1] + normal[2] * p[2] : static_cast<double>(image.instance_number);
    };
    std::ranges::sort(slices, {}, [&along](const auto& slice) { return along(slice.first); });
    DICOMImage first = slices.front().first;
    if (slices.size() > 1 && first.image_position && slices[1].first.image_position) {
        first.spacing_between_slices = std::abs(along(slices[1].first) - along(first));
    }
    first.frames = static_cast<std::uint32_t>(slices.size());
    first.pixels.clear();
    first.pixels.reserve(slices.size() * first.rows * first.columns);
    std::optional<double> earliest;
    for (const auto& [slice, name] : slices) {
        first.pixels.insert(first.pixels.end(), slice.pixels.begin(), slice.pixels.end());
        if (slice.acquisition_time) {
            earliest = earliest ? std::min(*earliest, *slice.acquisition_time) : *slice.acquisition_time;
        }
    }
    LoadedVolume loaded = volume_of(first, slices.front().second);
    loaded.record.acquisition_time = earliest;
    if (earliest) {
        loaded.record.slice_times.reserve(slices.size());
        for (const auto& slice : slices) {
            loaded.record.slice_times.push_back(slice.first.acquisition_time.value_or(*earliest) - *earliest);
        }
    }
    return loaded;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The watcher thread, its queue of volumes and the block of the graph. */
struct VolumeFolderSource::Impl
{
    Settings settings;
    SignalGeometry geometry;
    bool hasGeometry = false;
    double repetitionTime = 1.0;
    Index voxels = 0;

    std::mutex mutex;                /**< Guards the queue, the records and the end. */
    std::condition_variable arrived; /**< A volume arrived or the stream ended. */
    std::condition_variable wake;    /**< Wakes the watcher to stop. */
    std::deque<LoadedVolume> queue;
    std::vector<VolumeRecord> records;
    bool ended = false;
    bool stopping = false;
    std::atomic<std::uint64_t> lost{0};
    std::thread watcher;

    // The watcher's own state
    std::set<std::string> taken;                                                                        /**< Files read or given up. */
    std::map<std::string, std::pair<std::uintmax_t, std::chrono::steady_clock::time_point>> unreadable; /**< Size of files not yet readable, and since when. */
    std::map<std::string, std::vector<std::pair<DICOMImage, std::string>>> partial;                     /**< Slices of volumes still incomplete. */

    // The graph's block
    std::vector<std::vector<float>> block;
    Index blockSize = 0;
    Index acquired = 0;
    std::uint64_t firstSample = 0;
    std::uint64_t next = 0;

    /** Hands a volume to the queue; the first sets the geometry. */
    void deliver(LoadedVolume volume)
    {
        std::lock_guard lock(mutex);
        if (!hasGeometry) {
            geometry.kind = SignalGeometryKind::Volume;
            geometry.shape = volume.shape;
            geometry.voxel_size = volume.voxel_size;
            geometry.affine = volume.affine;
            geometry.frame = "scanner";
            repetitionTime = settings.repetition_time > 0.0 ? settings.repetition_time : (volume.repetition_time > 0.0 ? volume.repetition_time : 1.0);
            voxels = static_cast<Index>(volume.voxels.size());
            hasGeometry = true;
        }
        if (volume.shape != geometry.shape || static_cast<Index>(volume.voxels.size()) != voxels) {
            lost.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (queue.size() >= std::max<std::size_t>(settings.queue, 1)) {
            queue.pop_front();
            lost.fetch_add(1, std::memory_order_relaxed);
        }
        queue.push_back(std::move(volume));
        arrived.notify_all();
    }

    /** Reads the files that appeared since the last poll. */
    void poll()
    {
        std::vector<std::filesystem::path> files;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(settings.folder, error)) {
            const std::string name = entry.path().filename().string();
            if (!entry.is_regular_file(error) || name.empty() || name.front() == '.' || ends_with(name, ".tmp") || ends_with(name, ".part") ||
                taken.contains(name)) {
                continue;
            }
            files.push_back(entry.path());
        }
        std::ranges::sort(files);
        for (const std::filesystem::path& path : files) {
            const std::string name = path.filename().string();
            const std::uintmax_t size = std::filesystem::file_size(path, error);
            if (is_nifti(name)) {
                if (auto volume = load_nifti(path)) {
                    taken.insert(name);
                    deliver(std::move(*volume));
                } else {
                    give_up_unless_growing(name, size);
                }
                continue;
            }
            auto image = read_dicom(path);
            if (!image) {
                if (image.error().code == ErrorCode::Unsupported) {
                    taken.insert(name);
                    lost.fetch_add(1, std::memory_order_relaxed);
                } else {
                    give_up_unless_growing(name, size);
                }
                continue;
            }
            taken.insert(name);
            if (image->is_mosaic() || image->frames > 1) {
                deliver(volume_of(*image, name));
                continue;
            }
            const std::uint32_t needed = settings.slices_per_volume > 0 ? settings.slices_per_volume : image->images_in_acquisition;
            if (needed <= 1) {
                deliver(volume_of(*image, name));
                continue;
            }
            const std::string key = std::format("{}/{}", image->series_instance_uid, image->acquisition_number);
            std::vector<std::pair<DICOMImage, std::string>>& slices = partial[key];
            slices.emplace_back(std::move(*image), name);
            if (slices.size() >= needed) {
                std::vector<std::pair<DICOMImage, std::string>> complete = std::move(slices);
                partial.erase(key);
                deliver(volume_of(std::move(complete)));
            }
        }
    }

    /** A file that cannot be read is tried again at every poll; once its size has not changed for 2 s it is lost. */
    void give_up_unless_growing(const std::string& name, std::uintmax_t size)
    {
        const auto now = std::chrono::steady_clock::now();
        auto [entry, inserted] = unreadable.try_emplace(name, size, now);
        auto& [lastSize, since] = entry->second;
        if (!inserted && lastSize != size) {
            lastSize = size;
            since = now;
        }
        if (now - since >= std::chrono::seconds(2)) {
            taken.insert(name);
            unreadable.erase(entry);
            lost.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void watch()
    {
        while (true) {
            poll();
            std::unique_lock lock(mutex);
            if (wake.wait_for(lock, settings.poll, [this] { return stopping; })) {
                return;
            }
        }
    }
};

//=============================================================================================================

VolumeFolderSource::VolumeFolderSource(Settings settings)
: m_impl(std::make_unique<Impl>())
{
    m_impl->settings = std::move(settings);
}

//=============================================================================================================

EngineExpected<std::shared_ptr<VolumeFolderSource>> VolumeFolderSource::open(Settings settings)
{
    std::error_code error;
    if (!std::filesystem::is_directory(settings.folder, error)) {
        return engine_error(EngineErrorCode::Source, std::format("{} is no folder", settings.folder.string()));
    }
    std::shared_ptr<VolumeFolderSource> source(new VolumeFolderSource(std::move(settings)));
    Impl& d = *source->m_impl;
    d.watcher = std::thread([&d] { d.watch(); });
    std::unique_lock lock(d.mutex);
    if (!d.arrived.wait_for(lock, d.settings.first_volume, [&d] { return d.hasGeometry; })) {
        return engine_error(EngineErrorCode::Source,
                            std::format("no volume arrived in {} within {} ms", d.settings.folder.string(), d.settings.first_volume.count()));
    }
    return source;
}

//=============================================================================================================

VolumeFolderSource::~VolumeFolderSource()
{
    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->stopping = true;
    }
    m_impl->wake.notify_all();
    if (m_impl->watcher.joinable()) {
        m_impl->watcher.join();
    }
}

//=============================================================================================================

NodeSpec VolumeFolderSource::spec() const
{
    return {.type = "volume_folder_source", .inputs = {}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> VolumeFolderSource::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (!inputs.empty()) {
        return engine_error(EngineErrorCode::ShapeMismatch, "a source has no inputs");
    }
    Impl& d = *m_impl;
    std::lock_guard lock(d.mutex);
    d.blockSize = std::max<Index>(max_samples, 1);
    d.block.assign(static_cast<std::size_t>(d.blockSize), std::vector<float>(static_cast<std::size_t>(d.voxels)));
    return std::vector<SignalInfo>{{.channels = d.voxels, .sfreq = 1.0 / d.repetitionTime, .info = nullptr, .geometry = d.geometry}};
}

//=============================================================================================================

BlockResult VolumeFolderSource::acquire(std::chrono::nanoseconds timeout) noexcept
{
    return acquire_samples(m_impl->blockSize, timeout);
}

//=============================================================================================================

BlockResult VolumeFolderSource::acquire_samples(Index samples, std::chrono::nanoseconds timeout) noexcept
{
    Impl& d = *m_impl;
    if (d.blockSize <= 0) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (samples < 1 || samples > d.blockSize) {
        return std::unexpected(EngineErrorCode::InvalidParameter);
    }
    std::unique_lock lock(d.mutex);
    const auto wanted = static_cast<std::size_t>(samples);
    d.arrived.wait_for(lock, timeout, [&d, wanted] { return d.queue.size() >= wanted || d.ended; });
    if (d.queue.empty()) {
        d.acquired = 0;
        return std::unexpected(d.ended ? EngineErrorCode::EndOfStream : EngineErrorCode::Timeout);
    }
    if (d.queue.size() < wanted && !d.ended) {
        d.acquired = 0;
        return std::unexpected(EngineErrorCode::Timeout);
    }
    const std::size_t count = std::min(wanted, d.queue.size());
    d.firstSample = d.next;
    for (std::size_t i = 0; i < count; ++i) {
        LoadedVolume& volume = d.queue.front();
        std::swap(d.block[i], volume.voxels);
        volume.record.index = d.next++;
        d.records.push_back(std::move(volume.record));
        d.queue.pop_front();
    }
    d.acquired = static_cast<Index>(count);
    if (d.settings.volumes > 0 && d.next >= d.settings.volumes) {
        d.ended = true;
    }
    return {};
}

//=============================================================================================================

BlockResult VolumeFolderSource::process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    Impl& d = *m_impl;
    if (outputs.size() != 1 || d.acquired == 0) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    const BlockWriteView& out = outputs.front();
    double* data = out.data().data();
    const auto voxels = static_cast<std::size_t>(d.voxels);
    for (Index s = 0; s < std::min(d.acquired, out.samples()); ++s) {
        const std::vector<float>& volume = d.block[static_cast<std::size_t>(s)];
        double* column = data + static_cast<std::size_t>(s) * voxels;
        for (std::size_t i = 0; i < voxels; ++i) {
            column[i] = static_cast<double>(volume[i]);
        }
    }
    return {};
}

//=============================================================================================================

void VolumeFolderSource::reset() noexcept
{
}

//=============================================================================================================

Index VolumeFolderSource::acquired_samples() const noexcept MNE_NONBLOCKING
{
    return m_impl->acquired;
}

//=============================================================================================================

std::uint64_t VolumeFolderSource::acquired_first_sample() const noexcept MNE_NONBLOCKING
{
    return m_impl->firstSample;
}

//=============================================================================================================

std::uint64_t VolumeFolderSource::lost_samples() const noexcept
{
    return m_impl->lost.load(std::memory_order_relaxed);
}

//=============================================================================================================

std::vector<PublishedResultInfo> VolumeFolderSource::published_results() const
{
    return {{.name = "volume", .kind = ResultKind::Other, .description = "The newest volume delivered: its file, acquisition time and slice times."}};
}

//=============================================================================================================

EngineExpected<JSONObject> VolumeFolderSource::result_summary(std::string_view name) const
{
    if (name != "volume") {
        return engine_error(EngineErrorCode::UnknownData, std::format("a volume folder source publishes no result '{}'", name));
    }
    std::lock_guard lock(m_impl->mutex);
    const std::vector<VolumeRecord>& records = m_impl->records;
    JSONObject summary{{"name", "volume"}, {"kind", std::string(to_string(ResultKind::Other))}, {"version", static_cast<std::int64_t>(records.size())}, {"sample", 0}};
    summary.insert("lost", static_cast<std::int64_t>(lost_samples()));
    if (!records.empty()) {
        const VolumeRecord& newest = records.back();
        summary.insert("sample", static_cast<std::int64_t>(newest.index));
        summary.insert("file", newest.file);
        if (newest.acquisition_time) {
            summary.insert("acquisition_time", *newest.acquisition_time);
        }
        summary.insert("slices", static_cast<std::int64_t>(newest.slice_times.size()));
    }
    return summary;
}

//=============================================================================================================

std::optional<VolumeFolderSource::VolumeRecord> VolumeFolderSource::volume_record(std::uint64_t index) const
{
    std::lock_guard lock(m_impl->mutex);
    if (index >= m_impl->records.size()) {
        return std::nullopt;
    }
    return m_impl->records[static_cast<std::size_t>(index)];
}

//=============================================================================================================

const SignalGeometry& VolumeFolderSource::geometry() const noexcept
{
    return m_impl->geometry;
}

//=============================================================================================================

double VolumeFolderSource::repetition_time() const noexcept
{
    return m_impl->repetitionTime;
}

//=============================================================================================================

void VolumeFolderSource::stop()
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->ended = true;
    m_impl->arrived.notify_all();
}
