//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_mri.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests KSpaceReconstruction, MRIReconstructionStream and SequenceFeedbackOutput on blochsim://.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/allocation_counter.h"
#include <mne/acq/acquisition_device.h>
#include <mne/acq/devices/device_schemes.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_reader.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/mri_reconstruction_stream.h>
#include <mne/engine/nodes/sequence_feedback_output.h>
#include <mne/engine/nodes/stream_source.h>
#include <mne/math/matrix.h>
#include <mne/mri/kspace_reconstruction.h>
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstring>
#include <format>
#include <numbers>
#include <random>
#include <vector>
#include <string>
#include <utility>
#include <memory>
#include <span>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

/** The centred inverse DFT of k-space (ny lines of nx samples), straight from its definition. */
Matrix<std::complex<double>> inverse_dft(const std::vector<std::complex<double>>& kspace, std::ptrdiff_t nx, std::ptrdiff_t ny)
{
    Matrix<std::complex<double>> image(static_cast<std::size_t>(ny), static_cast<std::size_t>(nx));
    const auto fx = static_cast<double>(nx);
    const auto fy = static_cast<double>(ny);
    for (std::ptrdiff_t y = 0; y < ny; ++y) {
        for (std::ptrdiff_t x = 0; x < nx; ++x) {
            std::complex<double> sum;
            for (std::ptrdiff_t m = 0; m < ny; ++m) {
                for (std::ptrdiff_t s = 0; s < nx; ++s) {
                    const double phase = 2.0 * std::numbers::pi *
                        ((static_cast<double>(s) - 0.5 * fx) * (static_cast<double>(x) - 0.5 * fx) / fx +
                         (static_cast<double>(m) - 0.5 * fy) * (static_cast<double>(y) - 0.5 * fy) / fy);
                    sum += kspace[static_cast<std::size_t>(m * nx + s)] * std::polar(1.0, phase);
                }
            }
            image[static_cast<std::size_t>(y), static_cast<std::size_t>(x)] = sum / (fx * fy);
        }
    }
    return image;
}

void check_image(MatrixView<const std::complex<double>> image, MatrixView<const double> magnitude,
                 MatrixView<const std::complex<double>> expected, double tolerance)
{
    MNE_COMPARE(image.extents(), expected.extents());
    MNE_COMPARE(magnitude.extents(), expected.extents());
    for (std::size_t x = 0; x < expected.extent(1); ++x) {
        for (std::size_t y = 0; y < expected.extent(0); ++y) {
            MNE_VERIFY2(std::abs(image[y, x] - expected[y, x]) < tolerance, std::format("complex pixel [{}, {}]", y, x));
            MNE_VERIFY2(std::abs(magnitude[y, x] - std::abs(expected[y, x])) < tolerance, std::format("magnitude pixel [{}, {}]", y, x));
        }
    }
}

/** Reads @p samples complex samples of a one-coil k-space stream. */
std::vector<std::complex<double>> read_kspace(StreamReader& reader, std::size_t samples)
{
    std::vector<std::complex<double>> out;
    out.reserve(samples);
    while (out.size() < samples) {
        auto view = reader.acquire(1, 10s, samples - out.size());
        if (!view) {
            return out;
        }
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            for (std::size_t i = 0; i < view->part(p).samples; ++i) {
                std::complex<float> value;
                std::memcpy(&value, view->part(p).at(0, i), sizeof(value));
                out.emplace_back(value);
            }
        }
        static_cast<void>(reader.release(*view));
    }
    return out;
}

/** Reads @p count Float64 samples of @p channels channels, sample after sample. */
std::vector<double> read_doubles(StreamReader& reader, std::size_t count, std::size_t channels)
{
    std::vector<double> out;
    out.reserve(count * channels);
    while (out.size() < count * channels) {
        auto view = reader.acquire(1, 10s, count - out.size() / channels);
        if (!view) {
            return out;
        }
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            for (std::size_t s = 0; s < view->part(p).samples; ++s) {
                for (std::size_t c = 0; c < channels; ++c) {
                    double value = 0.0;
                    std::memcpy(&value, view->part(p).at(c, s), sizeof(double));
                    out.push_back(value);
                }
            }
        }
        static_cast<void>(reader.release(*view));
    }
    return out;
}

/** A one-coil k-space signal as StreamSource delivers it, one column per sample; line @p offsetLine's monitor is off. */
Matrix<double> kspace_rows(const std::vector<std::complex<double>>& kspace, std::ptrdiff_t nx, std::ptrdiff_t ny, double measuredOffset = 0.0, std::ptrdiff_t offsetLine = -1)
{
    Matrix<double> rows(2 + MRIReconstructionStream::trajectory_rows, static_cast<std::size_t>(nx * ny));
    for (std::ptrdiff_t line = 0; line < ny; ++line) {
        for (std::ptrdiff_t s = 0; s < nx; ++s) {
            const std::ptrdiff_t col = line * nx + s;
            const std::complex<double> value = kspace[static_cast<std::size_t>(col)];
            const double kx = static_cast<double>(s) - 0.5 * static_cast<double>(nx);
            const double ky = static_cast<double>(line) - 0.5 * static_cast<double>(ny);
            const double flags = (line == 0 ? 64.0 : 0.0) + (line == ny - 1 ? 128.0 : 0.0);
            const std::array sample{value.real(), value.imag(), kx, ky, 0.0, kx + (line == offsetLine ? measuredOffset : 0.0), ky, 0.0,
                                    static_cast<double>(line), static_cast<double>(s), static_cast<double>(nx), flags};
            std::ranges::copy(sample, &rows[0, static_cast<std::size_t>(col)]);
        }
    }
    return rows;
}

SignalInfo kspace_signal(std::ptrdiff_t nx, std::ptrdiff_t ny)
{
    SignalInfo info;
    info.channels = 2 + MRIReconstructionStream::trajectory_rows;
    info.sfreq = static_cast<double>(nx) * 100.0;
    info.geometry.kind = SignalGeometryKind::KSpace;
    info.geometry.shape = {static_cast<std::uint32_t>(nx), static_cast<std::uint32_t>(ny), 1};
    info.geometry.voxel_size = {2.0, 2.0, 5.0};
    return info;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineMRI
 *
 * @brief Tests the MR reconstruction and the closed loop of an MR sequence on the engine.
 */
class TestEngineMRI
{
public:
    void initTestCase();
    void kernelMatchesInverseDFT();
    void kernelCombinesCoils();
    void nodeReconstructsBlochsim();
    void nodeChecksTrajectory();
    void nodeLocalizesPointSource();
    void nodeIsAllocationFree();
    void closedLoopOnTheEngine();
    void registryCreatesNodes();
    void feedbackChecksItsStreamsAndParameters();
};

//=============================================================================================================

void TestEngineMRI::initTestCase()
{
    mne_test::install_malloc_hook();
    MNE_VERIFY(register_blochsim_scheme().ok());
}

//=============================================================================================================

void TestEngineMRI::kernelMatchesInverseDFT()
{
    // A power-of-two readout takes the FFT, any other the DFT; both give the centred inverse DFT
    std::mt19937_64 random(7); // NOLINT(bugprone-random-generator-seed): a fixed seed keeps the test reproducible
    std::normal_distribution<double> normal;
    for (const auto& [nx, ny] : {std::pair{16, 8}, std::pair{12, 10}, std::pair{32, 32}, std::pair{7, 5}, std::pair{8, 5}, std::pair{2, 3}}) {
        std::vector<std::complex<double>> kspace(static_cast<std::size_t>(nx * ny));
        for (std::complex<double>& value : kspace) {
            value = {normal(random), normal(random)};
        }
        KSpaceReconstruction reconstruction(nx, ny);
        MNE_COMPARE(reconstruction.uses_fft(), nx == 2 || nx == 8 || nx == 16 || nx == 32);
        // Lines in reverse order
        for (std::ptrdiff_t i = 0; i < ny; ++i) {
            const std::ptrdiff_t line = ny - 1 - i;
            MNE_VERIFY(reconstruction.add_line(line, 0, std::span<const std::complex<double>>(kspace.data() + line * nx, static_cast<std::size_t>(nx))));
            reconstruction.finish_line();
        }
        MNE_COMPARE(reconstruction.lines(), ny);
        const Matrix<std::complex<double>> expected = inverse_dft(kspace, nx, ny);
        const auto image = reconstruction.image();
        Matrix<double> magnitude(expected.extent(0), expected.extent(1));
        reconstruction.magnitude(magnitude);
        check_image(image, magnitude, expected, 1e-12);
        MNE_VERIFY(reconstruction.image(-1).empty());
        MNE_VERIFY(reconstruction.image(1).empty());
        if (nx != ny) {
            Matrix<double> transposed(expected.extent(1), expected.extent(0));
            std::fill_n(transposed.data_handle(), transposed.size(), -1.0);
            reconstruction.magnitude(transposed);
            MNE_VERIFY(std::ranges::all_of(std::span(transposed.data_handle(), transposed.size()), [](double pixel) { return pixel == -1.0; }));
        }
        reconstruction.reset();
        MNE_COMPARE(reconstruction.lines(), std::ptrdiff_t{0});
        MNE_VERIFY(std::ranges::all_of(std::span(image.data_handle(), image.size()), [](auto pixel) { return pixel == 0.0; }));
        MNE_VERIFY(!reconstruction.add_line(ny, 0, std::span<const std::complex<double>>(kspace.data(), static_cast<std::size_t>(nx))));
        MNE_VERIFY(!reconstruction.add_line(0, 1, std::span<const std::complex<double>>(kspace.data(), static_cast<std::size_t>(nx))));
        MNE_VERIFY(!reconstruction.add_line(0, 0, std::span<const std::complex<double>>(kspace.data(), static_cast<std::size_t>(nx - 1))));
    }
}

//=============================================================================================================

void TestEngineMRI::kernelCombinesCoils()
{
    // Two coils that see the centre of k-space with 3 and 4: a flat image of 5 / 64 combined
    KSpaceReconstruction reconstruction(8, 8, 2);
    MNE_COMPARE(reconstruction.coils(), std::ptrdiff_t{2});
    for (std::ptrdiff_t line = 0; line < 8; ++line) {
        std::vector<std::complex<double>> first(8);
        std::vector<std::complex<double>> second(8);
        if (line == 4) {
            first[4] = 3.0;
            second[4] = 4.0;
        }
        MNE_VERIFY(reconstruction.add_line(line, 0, first));
        MNE_VERIFY(reconstruction.add_line(line, 1, second));
        reconstruction.finish_line();
    }
    Matrix<double> magnitude(8, 8);
    reconstruction.magnitude(magnitude);
    MNE_VERIFY(std::ranges::all_of(std::span(magnitude.data_handle(), magnitude.size()), [](double pixel) { return std::abs(pixel - 5.0 / 64.0) < 1e-15; }));
}

//=============================================================================================================

void TestEngineMRI::nodeReconstructsBlochsim()
{
    // Two images of a 24 matrix (the DFT) and of a 32 matrix (the FFT), through StreamSource and the node
    for (const int matrix : {24, 32}) {
        auto device = AcquisitionDevice::open(std::format("blochsim://?matrix={}&pacing=free&frames=2&motion=30:10", matrix));
        MNE_VERIFY(device.hasValue());
        const SampleStream stream = device->findStream("kspace");
        auto reader = stream.reader(StreamReader::ReadMode::Lossless);
        MNE_VERIFY(reader.hasValue());
        auto source = std::make_shared<StreamSource>(stream, nullptr, StreamSource::Settings{.gating = true, .low_latency = false});
        auto reconstruction = std::make_shared<MRIReconstructionStream>();
        NodeGraph graph;
        graph.add("kspace", source).add("image", reconstruction).connect("kspace", "image");
        auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
        MNE_VERIFY(compiled.has_value());
        MNE_COMPARE(source->prepared_outputs().front().channels, std::ptrdiff_t{12});
        MNE_COMPARE(source->prepared_outputs().front().geometry.kind, SignalGeometryKind::KSpace);
        MNE_VERIFY(device->start().ok());
        MNE_VERIFY(BlockExecutor(*compiled).run());

        const auto n = static_cast<std::size_t>(matrix);
        const std::vector<std::complex<double>> all = read_kspace(*reader, 2 * n * n);
        MNE_COMPARE(all.size(), 2 * n * n);
        const std::vector<std::complex<double>> second(all.begin() + static_cast<std::ptrdiff_t>(n * n), all.end());
        MRIImageFrame frame;
        MNE_VERIFY(reconstruction->latest(frame) > 0);
        MNE_VERIFY(frame.complete);
        MNE_COMPARE(frame.frame, std::uint64_t{1});
        MNE_COMPARE(frame.lines, std::ptrdiff_t{matrix});
        const Matrix<std::complex<double>> expected = inverse_dft(second, matrix, matrix);
        double peak = 0.0;
        for (const auto& pixel : std::span(expected.data_handle(), expected.size())) {
            peak = std::max(peak, std::abs(pixel));
        }
        check_image(frame.image, frame.magnitude, expected, 1e-9 * peak);

        // The head turned during the second image: the gradient monitor followed it, every line passed the check
        const MRIReconstructionStream::TrajectoryCheck check = reconstruction->trajectory_check();
        MNE_COMPARE(check.lines_verified, static_cast<std::uint64_t>(2 * n));
        MNE_COMPARE(check.lines_failed, std::uint64_t{0});
        MNE_VERIFY(check.largest_error < 1e-3);
        MNE_COMPARE(reconstruction->frame_geometry().kind, SignalGeometryKind::ImageFrame);
        MNE_COMPARE(reconstruction->frame_geometry().shape[0], static_cast<std::uint32_t>(matrix));
        const auto summary = reconstruction->result_summary("image");
        MNE_VERIFY(summary.has_value());
        MNE_COMPARE((*summary)["frame"].to_int(), 1);
        MNE_COMPARE((*summary)["fft"].to_bool(), matrix == 32);
        MNE_COMPARE((*summary)["lines_verified"].to_int(), 2 * matrix);
        // Every line was published: the growing image
        MNE_COMPARE((*summary)["version"].to_int(), 2 * matrix);
        MNE_VERIFY(!reconstruction->result_summary("other").has_value());
    }
}

//=============================================================================================================

void TestEngineMRI::nodeChecksTrajectory()
{
    std::vector<std::complex<double>> kspace(64);
    for (std::size_t i = 0; i < kspace.size(); ++i) {
        kspace[i] = {std::cos(0.3 * static_cast<double>(i)), std::sin(0.1 * static_cast<double>(i))};
    }
    // Line 3's gradient monitor is 0.01 cycles off; only complete images are published
    constexpr auto channels = 2 + MRIReconstructionStream::trajectory_rows;
    const Matrix<double> rows = kspace_rows(kspace, 8, 8, 0.01, 3);
    MRIReconstructionStream node(MRIReconstructionStream::Settings{.publish_every_line = false, .trajectory_tolerance = 1e-3});
    SignalInfo sensors;
    sensors.channels = 12;
    sensors.sfreq = 800.0;
    MNE_VERIFY(!node.prepare(std::vector<SignalInfo>{sensors}, 64).has_value());
    SignalInfo odd = kspace_signal(8, 8);
    odd.channels = 11;
    MNE_VERIFY(!node.prepare(std::vector<SignalInfo>{odd}, 64).has_value());
    MNE_VERIFY(node.prepare(std::vector<SignalInfo>{kspace_signal(8, 8)}, 64).has_value());
    // Blocks that split readouts
    const std::vector<BlockView> first{BlockView(rows.data_handle(), channels, 30, 0, 800.0)};
    MNE_VERIFY(node.process(first, {}).has_value());
    const std::vector<BlockView> rest{BlockView(rows.data_handle() + 30 * channels, channels, 34, 30, 800.0)};
    MNE_VERIFY(node.process(rest, {}).has_value());
    const MRIReconstructionStream::TrajectoryCheck check = node.trajectory_check();
    MNE_COMPARE(check.lines_verified, std::uint64_t{7});
    MNE_COMPARE(check.lines_failed, std::uint64_t{1});
    MNE_VERIFY(std::abs(check.largest_error - 0.01) < 1e-12);
    MRIImageFrame frame;
    MNE_COMPARE(node.latest(frame), std::uint64_t{1});
    const auto expected = inverse_dft(kspace, 8, 8);
    check_image(frame.image, frame.magnitude, expected, 1e-12);
    // Live parameters
    MNE_COMPARE(std::get<bool>(*node.parameter("publish_every_line")), false);
    auto change = node.stage_parameter("trajectory_tolerance", 0.1);
    MNE_VERIFY(change.has_value() && *change);
    (*change)->commit();
    MNE_COMPARE(std::get<double>(*node.parameter("trajectory_tolerance")), 0.1);
    MNE_VERIFY(!node.stage_parameter("other", 1.0).has_value());
    MNE_COMPARE(node.parameters().size(), std::size_t{2});
    MNE_COMPARE(node.published_results().front().kind, ResultKind::ImageFrame);
}

//=============================================================================================================

void TestEngineMRI::nodeLocalizesPointSource()
{
    // A point at [1, nx - 2] gives separable phase ramps with constant amplitude across k-space.
    for (const auto& [nx, ny] : {std::pair{7, 5}, std::pair{8, 5}, std::pair{7, 6}, std::pair{8, 6}}) {
        const std::complex<double> amplitude(3.0, -4.0);
        const auto ramp = [](int k, int position, int n) {
            return std::polar(1.0, -2.0 * std::numbers::pi * (k - 0.5 * n) * (position - 0.5 * n) / n);
        };
        std::vector<std::complex<double>> kspace;
        for (int line = 0; line < ny; ++line) {
            for (int sample = 0; sample < nx; ++sample) {
                kspace.push_back(amplitude * ramp(line, 1, ny) * ramp(sample, nx - 2, nx));
            }
        }
        MRIReconstructionStream node;
        const auto rows = kspace_rows(kspace, nx, ny);
        MNE_VERIFY(node.prepare(std::array{kspace_signal(nx, ny)}, nx * ny).has_value());
        const BlockView block(rows.data_handle(), 2 + MRIReconstructionStream::trajectory_rows, nx * ny, 0, nx * 100.0);
        MNE_VERIFY(node.process(std::array{block}, {}).has_value());
        MNE_COMPARE(node.trajectory_check().lines_verified, static_cast<std::uint64_t>(ny));
        MRIImageFrame frame;
        MNE_COMPARE(node.latest(frame), static_cast<std::uint64_t>(ny));
        Matrix<std::complex<double>> expected(static_cast<std::size_t>(ny), static_cast<std::size_t>(nx));
        expected[1, static_cast<std::size_t>(nx - 2)] = amplitude;
        check_image(frame.image, frame.magnitude, expected, 1e-12);
        const std::span pixels(frame.magnitude.data_handle(), frame.magnitude.size());
        MNE_COMPARE(std::ranges::max_element(pixels) - pixels.begin(), 1 + (nx - 2) * ny);
    }
}

//=============================================================================================================

void TestEngineMRI::nodeIsAllocationFree()
{
    std::vector<std::complex<double>> kspace(32 * 32, std::complex<double>(1.0, 0.5));
    constexpr auto channels = 2 + MRIReconstructionStream::trajectory_rows;
    const Matrix<double> rows = kspace_rows(kspace, 32, 32);
    MRIReconstructionStream node;
    MNE_VERIFY(node.prepare(std::vector<SignalInfo>{kspace_signal(32, 32)}, 32).has_value());
    MNE_VERIFY(node.spec().allocation_free);
    std::uint64_t allocations = 0;
    for (std::ptrdiff_t line = 0; line < 32; ++line) {
        const std::vector<BlockView> inputs{BlockView(rows.data_handle() + line * 32 * channels, channels, 32, static_cast<std::uint64_t>(line * 32), 3200.0)};
        mne_test::AllocationScope scope;
        const bool processed = node.process(inputs, {}).has_value();
        allocations += scope.stop();
        MNE_VERIFY(processed);
    }
    if constexpr (mne_test::kMallocCounted) {
        MNE_COMPARE(allocations, std::uint64_t{0});
    }
    MRIImageFrame frame;
    MNE_COMPARE(node.latest(frame), std::uint64_t{32});
    MNE_VERIFY(frame.complete);
}

//=============================================================================================================

void TestEngineMRI::closedLoopOnTheEngine()
{
    // blochsim in lockstep: k-space -> reconstruction, its tracker -> motion correction, a synthetic EEG -> flip requests
    auto mr = AcquisitionDevice::open("blochsim://?matrix=24&pacing=lockstep&frames=1&motion=7:15&lockstep_timeout=5000");
    auto eeg = AcquisitionDevice::open("synthetic://?eeg=2&sfreq=1000&realtime=0&interval=0.1&targets=0&duration=2&seed=3");
    MNE_VERIFY(mr.hasValue() && eeg.hasValue());
    auto rfCapture = mr->findStream("rf_capture").reader(StreamReader::ReadMode::Lossless);
    auto sequence = mr->findStream("sequence").reader(StreamReader::ReadMode::Lossless);
    MNE_VERIFY(rfCapture.hasValue() && sequence.hasValue());
    const StreamSource::Settings gating{.gating = true, .low_latency = false};
    auto kspace = std::make_shared<StreamSource>(mr->findStream("kspace"), nullptr, gating);
    auto tracker = std::make_shared<StreamSource>(mr->findStream("tracker"), nullptr, gating);
    auto trigger = std::make_shared<StreamSource>(eeg->findStream("synthetic"), nullptr, gating);
    auto reconstruction = std::make_shared<MRIReconstructionStream>();
    SequenceFeedbackOutput::Settings flipSettings;
    flipSettings.trigger_channel = 2;
    auto flip = std::make_shared<SequenceFeedbackOutput>(mr->findStream("rf"), flipSettings);
    auto pose = std::make_shared<SequenceFeedbackOutput>(mr->findStream("pmc"), SequenceFeedbackOutput::Settings{});
    MNE_COMPARE(flip->spec().person_output, PersonOutput::Stimulation);
    MNE_COMPARE(pose->spec().person_output, PersonOutput::None);
    NodeGraph graph;
    graph.add("kspace", kspace).add("tracker", tracker).add("eeg", trigger);
    graph.add("image", reconstruction).add("flip", flip).add("pose", pose);
    graph.connect("kspace", "image").connect("eeg", "flip").connect("tracker", "pose");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 24});
    MNE_VERIFY(compiled.has_value());
    MNE_VERIFY(flip->controls_flip());
    MNE_VERIFY(!pose->controls_flip());
    MNE_VERIFY(eeg->start().ok());
    MNE_VERIFY(mr->start().ok());
    MNE_VERIFY(BlockExecutor(*compiled).run());

    // The first standard of the oddball comes after 100 to 110 ms: from the next TRs on the sequence plays 30 degrees
    const std::vector<double> played = read_doubles(*sequence, 24, 8);
    MNE_COMPARE(played.size(), std::size_t{24 * 8});
    MNE_VERIFY(flip->triggers() >= 1);
    std::size_t firstBoost = 24;
    for (std::size_t tr = 0; tr < 24; ++tr) {
        if (std::abs(played[tr * 8] - 30.0) < 1e-9 && firstBoost == 24) {
            firstBoost = tr;
        }
        MNE_COMPARE(played[tr * 8], firstBoost <= tr ? 30.0 : 15.0);      // latched
        MNE_COMPARE(played[tr * 8 + 7], 0.0);                             // never late in lockstep
        MNE_COMPARE(std::abs(played[tr * 8 + 5] - 15.0) < 1e-9, tr >= 7); // the axes follow the head from TR 7 on
    }
    MNE_VERIFY2(firstBoost >= 10 && firstBoost <= 13, std::format("{}", firstBoost));
    const std::vector<double> recorded = read_doubles(*rfCapture, 24, 2);
    MNE_COMPARE(recorded.size(), std::size_t{48});
    MNE_COMPARE(recorded[firstBoost * 2 + 1], 30.0);
    MNE_COMPARE(reconstruction->trajectory_check().lines_verified, std::uint64_t{24});
}

//=============================================================================================================

void TestEngineMRI::registryCreatesNodes()
{
    const NodeRegistry& registry = NodeRegistry::instance();
    MNE_VERIFY(registry.has_node("mri_reconstruction_stream"));
    MNE_VERIFY(registry.has_node("sequence_feedback_output"));
    MNE_COMPARE(registry.parameters("mri_reconstruction_stream").size(), std::size_t{2});
    MNE_COMPARE(registry.parameters("sequence_feedback_output").size(), std::size_t{3});
    JSONObject reconstructionAttributes;
    reconstructionAttributes.insert("publish_every_line", false);
    auto reconstruction = registry.create("mri_reconstruction_stream", reconstructionAttributes);
    MNE_VERIFY(reconstruction.has_value());
    MNE_COMPARE((*reconstruction)->spec().type, std::string("mri_reconstruction_stream"));
    JSONObject negative;
    negative.insert("trajectory_tolerance", -1.0);
    MNE_VERIFY(!registry.create("mri_reconstruction_stream", negative).has_value());
    JSONObject feedbackAttributes;
    feedbackAttributes.insert("uri", "blochsim://?matrix=8&pacing=free&frames=1");
    feedbackAttributes.insert("stream", "rf");
    feedbackAttributes.insert("trigger_channel", 0);
    auto feedback = registry.create("sequence_feedback_output", feedbackAttributes);
    MNE_VERIFY(feedback.has_value());
    MNE_COMPARE((*feedback)->spec().person_output, PersonOutput::Stimulation);
    MNE_VERIFY(!registry.create("sequence_feedback_output", JSONObject()).has_value());
}

//=============================================================================================================

void TestEngineMRI::feedbackChecksItsStreamsAndParameters()
{
    auto mr = AcquisitionDevice::open("blochsim://?matrix=8&pacing=free&frames=1");
    MNE_VERIFY(mr.hasValue());
    SequenceFeedbackOutput::Settings settings;
    settings.trigger_channel = 1;
    SequenceFeedbackOutput flip(mr->findStream("rf"), settings);
    MNE_COMPARE(flip.parameters().size(), std::size_t{3});
    // Before it is prepared a change is the setting itself, nothing to commit
    for (const auto& [id, value] : {std::pair<const char*, NodeParameterValue>{"flip_deg", NodeParameterValue(45.0)},
                                    std::pair<const char*, NodeParameterValue>{"hold", NodeParameterValue(0.01)},
                                    std::pair<const char*, NodeParameterValue>{"correct_motion", NodeParameterValue(false)}}) {
        const auto staged = flip.stage_parameter(id, value);
        MNE_VERIFY(staged.has_value() && *staged == nullptr);
        MNE_VERIFY(flip.parameter(id).value() == value);
    }
    MNE_COMPARE(flip.settings().flip_deg, 45.0);
    MNE_COMPARE(flip.settings().hold, 0.01);
    MNE_VERIFY(!flip.settings().correct_motion);
    MNE_COMPARE(flip.parameter("gain").error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(flip.stage_parameter("gain", NodeParameterValue(1.0)).error().code, EngineErrorCode::InvalidParameter);

    // One input, an output stream that begins with "valid", a trigger row within the input
    const SignalInfo input{.channels = 2, .sfreq = 1000.0, .info = nullptr, .geometry = {}};
    const std::array<SignalInfo, 2> two{input, input};
    MNE_COMPARE(flip.prepare(two, 16).error().code, EngineErrorCode::ShapeMismatch);
    SequenceFeedbackOutput fromInput(mr->findStream("kspace"), settings);
    MNE_COMPARE(fromInput.prepare(std::span(&input, 1), 16).error().code, EngineErrorCode::Source);
    SequenceFeedbackOutput::Settings beyond = settings;
    beyond.trigger_channel = 2;
    MNE_COMPARE(SequenceFeedbackOutput(mr->findStream("rf"), beyond).prepare(std::span(&input, 1), 16).error().code, EngineErrorCode::ShapeMismatch);
    MNE_COMPARE(SequenceFeedbackOutput(mr->findStream("pmc"), SequenceFeedbackOutput::Settings{}).prepare(std::span(&input, 1), 16).error().code,
                EngineErrorCode::ShapeMismatch); // a pose needs six rows
    std::array<double, 32> block{};
    MNE_COMPARE(flip.process(std::array{BlockView(block.data(), 2, 16, 0, 1000.0)}, {}).error(), EngineErrorCode::NotPrepared);
    MNE_VERIFY(flip.prepare(std::span(&input, 1), 16).has_value());
    MNE_COMPARE(flip.process(std::array{BlockView(block.data(), 1, 16, 0, 1000.0)}, {}).error(), EngineErrorCode::ShapeMismatch);
    MNE_VERIFY(flip.process(std::array{BlockView(block.data(), 2, 0, 0, 1000.0)}, {}).has_value());

    // A trigger that rises once is counted once, however long it stays up; reset() forgets the level
    for (std::size_t s = 0; s < 16; ++s) {
        block[2 * s + 1] = 1.0;
    }
    MNE_VERIFY(flip.process(std::array{BlockView(block.data(), 2, 16, 0, 1000.0)}, {}).has_value());
    MNE_VERIFY(flip.process(std::array{BlockView(block.data(), 2, 16, 16, 1000.0)}, {}).has_value());
    MNE_COMPARE(flip.triggers(), std::uint64_t{1});
    flip.reset();
    MNE_VERIFY(flip.process(std::array{BlockView(block.data(), 2, 16, 32, 1000.0)}, {}).has_value());
    MNE_COMPARE(flip.triggers(), std::uint64_t{2});

    // Prepared, a change is staged and takes effect when committed at a block boundary
    for (const auto& [id, value] : {std::pair<const char*, NodeParameterValue>{"flip_deg", NodeParameterValue(60.0)},
                                    std::pair<const char*, NodeParameterValue>{"hold", NodeParameterValue(0.5)},
                                    std::pair<const char*, NodeParameterValue>{"correct_motion", NodeParameterValue(true)}}) {
        auto staged = flip.stage_parameter(id, value);
        MNE_VERIFY(staged.has_value() && *staged != nullptr);
        (*staged)->commit();
        MNE_VERIFY(flip.parameter(id).value() == value);
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestEngineMRI, MNE_TEST(kernelMatchesInverseDFT), MNE_TEST(kernelCombinesCoils), MNE_TEST(nodeReconstructsBlochsim), MNE_TEST(nodeChecksTrajectory), MNE_TEST(nodeLocalizesPointSource), MNE_TEST(nodeIsAllocationFree), MNE_TEST(closedLoopOnTheEngine), MNE_TEST(registryCreatesNodes), MNE_TEST(feedbackChecksItsStreamsAndParameters))
