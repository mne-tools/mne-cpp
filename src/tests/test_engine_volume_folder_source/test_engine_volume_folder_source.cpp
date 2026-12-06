//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_volume_folder_source.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests VolumeFolderSource: DICOM slices, mosaics and NIfTI volumes written into a folder while the graph streams them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/volume_folder_source.h>
#include <mne/io/dicom/dicom_file.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace std::chrono_literals;

namespace
{

constexpr int kColumns = 4;
constexpr int kRows = 3;
constexpr int kSlices = 4;

/** The value of voxel (x, y, z) of volume @p v. */
float voxel_value(int v, int x, int y, int z)
{
    return static_cast<float>(1000 * v + 100 * z + 10 * y + x);
}

/** Slice @p z of volume @p v as a single-slice DICOM image, axial at z * 3 mm. */
DICOMImage slice_image(int v, int z)
{
    DICOMImage image;
    image.rows = kRows;
    image.columns = kColumns;
    image.pixel_spacing = {2.0, 2.0};
    image.slice_thickness = 3.0;
    image.image_position = std::array<double, 3>{-4.0, -3.0, 3.0 * z};
    image.image_orientation = std::array<double, 6>{1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    image.series_instance_uid = "2.25.77";
    image.acquisition_number = v + 1;
    image.instance_number = v * kSlices + z + 1;
    image.images_in_acquisition = kSlices;
    image.repetition_time = 2000.0;
    image.acquisition_time = 36000.0 + 2.0 * v + 0.5 * z;
    for (int y = 0; y < kRows; ++y) {
        for (int x = 0; x < kColumns; ++x) {
            image.pixels.push_back(voxel_value(v, x, y, z));
        }
    }
    return image;
}

/** Volume @p v as a Siemens mosaic of 2 x 2 tiles. */
DICOMImage mosaic_image(int v)
{
    DICOMImage image = slice_image(v, 0);
    image.rows = 2 * kRows;
    image.columns = 2 * kColumns;
    image.mosaic_images = kSlices;
    image.images_in_acquisition = 0;
    image.pixels.assign(static_cast<std::size_t>(image.rows * image.columns), 0.0F);
    for (int z = 0; z < kSlices; ++z) {
        for (int y = 0; y < kRows; ++y) {
            for (int x = 0; x < kColumns; ++x) {
                const auto at = ((z / 2) * kRows + y) * image.columns + (z % 2) * kColumns + x;
                image.pixels[static_cast<std::size_t>(at)] = voxel_value(v, x, y, z);
            }
        }
    }
    return image;
}

/** Writes volume @p v as a NIfTI-1 file of float32 voxels, 2 x 2 x 3 mm, TR 1.5 s. */
void write_nifti(const std::filesystem::path& path, int v)
{
    std::array<char, 352> header{};
    const auto put = [&header](std::size_t at, const auto value) {
        std::memcpy(header.data() + at, &value, sizeof(value));
    };
    put(0, std::int32_t{348});
    const std::array<std::int16_t, 8> dims{3, kColumns, kRows, kSlices, 1, 1, 1, 1};
    for (std::size_t i = 0; i < dims.size(); ++i) {
        put(40 + 2 * i, dims[i]);
    }
    put(70, std::int16_t{16});
    put(72, std::int16_t{32});
    const std::array<float, 8> pixdim{1.0F, 2.0F, 2.0F, 3.0F, 1.5F, 0.0F, 0.0F, 0.0F};
    for (std::size_t i = 0; i < pixdim.size(); ++i) {
        put(76 + 4 * i, pixdim[i]);
    }
    put(108, 352.0F);
    put(112, 1.0F);
    header[123] = 2 | 8; // mm, s
    put(254, std::int16_t{1});
    const std::array<float, 12> srow{2.0F, 0.0F, 0.0F, -4.0F, 0.0F, 2.0F, 0.0F, -3.0F, 0.0F, 0.0F, 3.0F, 0.0F};
    for (std::size_t i = 0; i < srow.size(); ++i) {
        put(280 + 4 * i, srow[i]);
    }
    std::memcpy(header.data() + 344, "n+1", 4);
    std::vector<float> voxels;
    for (int z = 0; z < kSlices; ++z) {
        for (int y = 0; y < kRows; ++y) {
            for (int x = 0; x < kColumns; ++x) {
                voxels.push_back(voxel_value(v, x, y, z));
            }
        }
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(header.data(), header.size());
    file.write(reinterpret_cast<const char*>(voxels.data()), static_cast<std::streamsize>(voxels.size() * sizeof(float)));
}

/** A sink that keeps every block it receives. */
class CaptureNode : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "capture", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = false};
    }

    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/) override
    {
        m_signal = inputs.front();
        return std::vector<SignalInfo>{};
    }

    // A test sink: it allocates and locks, which its spec declares (allocation_free = false)
    MNE_NONBLOCKING_UNCHECKED_BEGIN
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        std::lock_guard lock(m_mutex);
        for (Index s = 0; s < inputs.front().samples(); ++s) {
            m_volumes.emplace_back(inputs.front().data().col(s));
        }
        return {};
    }
    MNE_NONBLOCKING_UNCHECKED_END

    void reset() noexcept override
    {
    }

    std::vector<VectorXd> volumes()
    {
        std::lock_guard lock(m_mutex);
        return m_volumes;
    }

    const SignalInfo& signal() const
    {
        return m_signal;
    }

private:
    std::mutex m_mutex;
    std::vector<VectorXd> m_volumes;
    SignalInfo m_signal;
};

/** Checks that @p volume holds volume @p v, x fastest. */
bool holds_volume(const VectorXd& volume, int v)
{
    if (volume.size() != kColumns * kRows * kSlices) {
        return false;
    }
    for (int z = 0; z < kSlices; ++z) {
        for (int y = 0; y < kRows; ++y) {
            for (int x = 0; x < kColumns; ++x) {
                if (volume((z * kRows + y) * kColumns + x) != static_cast<double>(voxel_value(v, x, y, z))) {
                    return false;
                }
            }
        }
    }
    return true;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineVolumeFolderSource
 *
 * @brief Tests the real-time fMRI folder watch.
 */
class TestEngineVolumeFolderSource : public QObject
{
    Q_OBJECT

private slots:
    void dicomSlicesWrittenWhileStreaming();
    void mosaicVolumes();
    void niftiVolumes();
    void registryAndErrors();
};

//=============================================================================================================

void TestEngineVolumeFolderSource::dicomSlicesWrittenWhileStreaming()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path folder(dir.path().toStdString());
    // The first volume is there before the source opens, its slices written in shuffled order
    for (const int z : {2, 0, 3, 1}) {
        QVERIFY(write_dicom(folder / std::format("v000_s{}.dcm", z), slice_image(0, z)).has_value());
    }
    VolumeFolderSource::Settings settings;
    settings.folder = folder;
    settings.volumes = 5;
    settings.poll = 10ms;
    auto source = VolumeFolderSource::open(settings);
    QVERIFY(source.has_value());
    QCOMPARE((*source)->geometry().kind, SignalGeometryKind::Volume);
    QCOMPARE((*source)->geometry().shape, (std::array<std::uint32_t, 3>{kColumns, kRows, kSlices}));
    QCOMPARE((*source)->repetition_time(), 2.0);
    // Slices 3 mm apart along z; RAS negates the axial x and y of DICOM's LPS
    QCOMPARE((*source)->geometry().affine[0], -2.0);
    QCOMPARE((*source)->geometry().affine[10], 3.0);
    QCOMPARE((*source)->geometry().affine[11], 0.0);

    auto capture = std::make_shared<CaptureNode>();
    NodeGraph graph;
    graph.add("fmri", *source).add("capture", capture).connect("fmri", "capture");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 1});
    QVERIFY(compiled.has_value());
    QCOMPARE(capture->signal().channels, Index{kColumns * kRows * kSlices});
    QCOMPARE(capture->signal().sfreq, 0.5);

    // The scanner exports four more volumes while the graph runs: one through a temporary name, one written in two halves
    std::thread scanner([&folder] {
        for (int v = 1; v < 5; ++v) {
            std::this_thread::sleep_for(30ms);
            for (int z = 0; z < kSlices; ++z) {
                const std::filesystem::path path = folder / std::format("v{:03}_s{}.dcm", v, z);
                if (v == 2) {
                    const std::filesystem::path temporary = folder / std::format("v{:03}_s{}.dcm.part", v, z);
                    static_cast<void>(write_dicom(temporary, slice_image(v, z)));
                    std::filesystem::rename(temporary, path);
                } else if (v == 3 && z == 1) {
                    const std::filesystem::path whole = folder / ".whole";
                    static_cast<void>(write_dicom(whole, slice_image(v, z)));
                    std::ifstream in(whole, std::ios::binary);
                    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    std::ofstream out(path, std::ios::binary);
                    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size() / 2));
                    out.flush();
                    std::this_thread::sleep_for(25ms);
                    out.write(bytes.data() + bytes.size() / 2, static_cast<std::streamsize>(bytes.size() - bytes.size() / 2));
                } else {
                    static_cast<void>(write_dicom(path, slice_image(v, z)));
                }
            }
        }
    });
    const bool ran = BlockExecutor(*compiled).run().has_value();
    scanner.join();
    QVERIFY(ran);
    const std::vector<VectorXd> volumes = capture->volumes();
    QCOMPARE(volumes.size(), std::size_t{5});
    for (int v = 0; v < 5; ++v) {
        QVERIFY2(holds_volume(volumes[static_cast<std::size_t>(v)], v), qPrintable(QString("volume %1").arg(v)));
    }
    QCOMPARE((*source)->lost_samples(), std::uint64_t{0});
    // The acquisition time of each volume and the times of its slices
    const auto record = (*source)->volume_record(3);
    QVERIFY(record.has_value());
    QCOMPARE(record->index, std::uint64_t{3});
    QVERIFY(std::abs(record->acquisition_time.value_or(0.0) - 36006.0) < 1e-6);
    QCOMPARE(record->slice_times.size(), std::size_t{kSlices});
    QVERIFY(std::abs(record->slice_times[3] - 1.5) < 1e-6);
    QVERIFY(!(*source)->volume_record(5).has_value());
    const auto summary = (*source)->result_summary("volume");
    QVERIFY(summary.has_value());
    QCOMPARE((*summary)["version"].to_int(), 5);
    QCOMPARE((*summary)["slices"].to_int(), kSlices);
    QVERIFY(!(*source)->result_summary("other").has_value());
}

//=============================================================================================================

void TestEngineVolumeFolderSource::mosaicVolumes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path folder(dir.path().toStdString());
    QVERIFY(write_dicom(folder / "mosaic_000.dcm", mosaic_image(0)).has_value());
    VolumeFolderSource::Settings settings;
    settings.folder = folder;
    settings.repetition_time = 0.8;
    settings.poll = 10ms;
    auto source = VolumeFolderSource::open(settings);
    QVERIFY(source.has_value());
    QCOMPARE((*source)->repetition_time(), 0.8);
    QVERIFY((*source)->prepare({}, 2).has_value());
    QVERIFY(write_dicom(folder / "mosaic_001.dcm", mosaic_image(1)).has_value());
    // A volume of another shape is skipped and counted
    DICOMImage other = slice_image(9, 0);
    other.images_in_acquisition = 0;
    QVERIFY(write_dicom(folder / "mosaic_002.dcm", other).has_value());
    QVERIFY(write_dicom(folder / "mosaic_003.dcm", mosaic_image(3)).has_value());
    MatrixXd block(kColumns * kRows * kSlices, 2);
    const std::vector<BlockWriteView> outputs{BlockWriteView(block.data(), block.rows(), 2, 0, 1.25)};
    QVERIFY((*source)->acquire(5s).has_value());
    QCOMPARE((*source)->acquired_samples(), Index{2});
    QCOMPARE((*source)->acquired_first_sample(), std::uint64_t{0});
    QVERIFY((*source)->process({}, outputs).has_value());
    QVERIFY(holds_volume(block.col(0), 0));
    QVERIFY(holds_volume(block.col(1), 1));
    QVERIFY((*source)->acquire_samples(1, 5s).has_value());
    QVERIFY((*source)->process({}, outputs).has_value());
    QVERIFY(holds_volume(block.col(0), 3));
    QCOMPARE((*source)->lost_samples(), std::uint64_t{1});
    QCOMPARE((*source)->acquire(20ms).error(), EngineErrorCode::Timeout);
    (*source)->stop();
    QCOMPARE((*source)->acquire(20ms).error(), EngineErrorCode::EndOfStream);
}

//=============================================================================================================

void TestEngineVolumeFolderSource::niftiVolumes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path folder(dir.path().toStdString());
    write_nifti(folder / "bold_000.nii", 0);
    VolumeFolderSource::Settings settings;
    settings.folder = folder;
    settings.volumes = 2;
    settings.poll = 10ms;
    auto source = VolumeFolderSource::open(settings);
    QVERIFY(source.has_value());
    QCOMPARE((*source)->geometry().shape, (std::array<std::uint32_t, 3>{kColumns, kRows, kSlices}));
    QCOMPARE((*source)->repetition_time(), 1.5);
    QVERIFY(std::abs((*source)->geometry().voxel_size[2] - 3.0) < 1e-6);
    QVERIFY(std::abs((*source)->geometry().affine[3] + 4.0) < 1e-4);
    write_nifti(folder / "bold_001.nii", 1);
    QVERIFY((*source)->prepare({}, 1).has_value());
    MatrixXd block(kColumns * kRows * kSlices, 1);
    const std::vector<BlockWriteView> outputs{BlockWriteView(block.data(), block.rows(), 1, 0, 1.0 / 1.5)};
    for (int v = 0; v < 2; ++v) {
        QVERIFY((*source)->acquire(5s).has_value());
        QVERIFY((*source)->process({}, outputs).has_value());
        QVERIFY2(holds_volume(block.col(0), v), qPrintable(QString::number(v)));
    }
    QCOMPARE((*source)->acquire(5s).error(), EngineErrorCode::EndOfStream);
}

//=============================================================================================================

void TestEngineVolumeFolderSource::registryAndErrors()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path folder(dir.path().toStdString());
    VolumeFolderSource::Settings settings;
    settings.folder = folder;
    settings.first_volume = 50ms;
    QVERIFY(!VolumeFolderSource::open(settings).has_value()); // nothing arrives
    settings.folder = folder / "missing";
    QVERIFY(!VolumeFolderSource::open(settings).has_value());

    QVERIFY(write_dicom(folder / "slice.dcm", slice_image(0, 0)).has_value());
    const NodeRegistry& registry = NodeRegistry::instance();
    QVERIFY(registry.has_node("volume_folder_source"));
    JSONObject attributes;
    attributes.insert("folder", folder.string());
    attributes.insert("slices_per_volume", 1);
    attributes.insert("poll_ms", 10);
    auto node = registry.create("volume_folder_source", attributes);
    QVERIFY(node.has_value());
    QCOMPARE((*node)->spec().type, std::string("volume_folder_source"));
    QCOMPARE((*node)->spec().outputs.size(), std::size_t{1});
    QVERIFY(!registry.create("volume_folder_source", JSONObject()).has_value());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineVolumeFolderSource)
#include "test_engine_volume_folder_source.moc"
