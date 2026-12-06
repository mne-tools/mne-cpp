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
#include <mne/mri/kspace_reconstruction.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <format>
#include <numbers>
#include <random>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace std::chrono_literals;

namespace
{

/** The centred inverse DFT of k-space (ny lines of nx samples), straight from its definition. */
MatrixXcd inverse_dft(const std::vector<std::complex<double>>& kspace, Index nx, Index ny)
{
    MatrixXcd image = MatrixXcd::Zero(ny, nx);
    const auto fx = static_cast<double>(nx);
    const auto fy = static_cast<double>(ny);
    for (Index y = 0; y < ny; ++y) {
        for (Index x = 0; x < nx; ++x) {
            std::complex<double> sum;
            for (Index m = 0; m < ny; ++m) {
                for (Index s = 0; s < nx; ++s) {
                    const double phase = 2.0 * std::numbers::pi *
                        ((static_cast<double>(s) - 0.5 * fx) * (static_cast<double>(x) - 0.5 * fx) / fx +
                         (static_cast<double>(m) - 0.5 * fy) * (static_cast<double>(y) - 0.5 * fy) / fy);
                    sum += kspace[static_cast<std::size_t>(m * nx + s)] * std::polar(1.0, phase);
                }
            }
            image(y, x) = sum / (fx * fy);
        }
    }
    return image;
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
MatrixXd kspace_rows(const std::vector<std::complex<double>>& kspace, Index nx, Index ny, double measuredOffset = 0.0, Index offsetLine = -1)
{
    MatrixXd rows = MatrixXd::Zero(2 + MRIReconstructionStream::trajectory_rows, nx * ny);
    for (Index line = 0; line < ny; ++line) {
        for (Index s = 0; s < nx; ++s) {
            const Index col = line * nx + s;
            const std::complex<double> value = kspace[static_cast<std::size_t>(col)];
            const double kx = static_cast<double>(s) - 0.5 * static_cast<double>(nx);
            const double ky = static_cast<double>(line) - 0.5 * static_cast<double>(ny);
            const double flags = (line == 0 ? 64.0 : 0.0) + (line == ny - 1 ? 128.0 : 0.0);
            rows.col(col) << value.real(), value.imag(), kx, ky, 0.0, kx + (line == offsetLine ? measuredOffset : 0.0), ky, 0.0, static_cast<double>(line),
                static_cast<double>(s), static_cast<double>(nx), flags;
        }
    }
    return rows;
}

SignalInfo kspace_signal(Index nx, Index ny)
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
class TestEngineMRI : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void kernelMatchesInverseDFT();
    void kernelCombinesCoils();
    void nodeReconstructsBlochsim();
    void nodeChecksTrajectory();
    void nodeIsAllocationFree();
    void closedLoopOnTheEngine();
    void registryCreatesNodes();
};

//=============================================================================================================

void TestEngineMRI::initTestCase()
{
    mne_test::install_malloc_hook();
    QVERIFY(register_blochsim_scheme().ok());
}

//=============================================================================================================

void TestEngineMRI::kernelMatchesInverseDFT()
{
    // A power-of-two readout takes the FFT, any other the DFT; both give the centred inverse DFT
    std::mt19937_64 random(7); // NOLINT(bugprone-random-generator-seed): a fixed seed keeps the test reproducible
    std::normal_distribution<double> normal;
    for (const auto& [nx, ny] : {std::pair<Index, Index>{16, 8}, std::pair<Index, Index>{12, 10}, std::pair<Index, Index>{32, 32}}) {
        std::vector<std::complex<double>> kspace(static_cast<std::size_t>(nx * ny));
        for (std::complex<double>& value : kspace) {
            value = {normal(random), normal(random)};
        }
        KSpaceReconstruction reconstruction(nx, ny);
        QCOMPARE(reconstruction.uses_fft(), nx == 16 || nx == 32);
        // Lines in reverse order
        for (Index i = 0; i < ny; ++i) {
            const Index line = ny - 1 - i;
            QVERIFY(reconstruction.add_line(line, 0, std::span<const std::complex<double>>(kspace.data() + line * nx, static_cast<std::size_t>(nx))));
            reconstruction.finish_line();
        }
        QCOMPARE(reconstruction.lines(), ny);
        const MatrixXcd expected = inverse_dft(kspace, nx, ny);
        QVERIFY2((reconstruction.image() - expected).cwiseAbs().maxCoeff() < 1e-12, qPrintable(QString("%1 x %2").arg(nx).arg(ny)));
        MatrixXd magnitude(ny, nx);
        reconstruction.magnitude(magnitude);
        QVERIFY((magnitude - expected.cwiseAbs()).cwiseAbs().maxCoeff() < 1e-12);
        reconstruction.reset();
        QCOMPARE(reconstruction.lines(), Index{0});
        QCOMPARE(reconstruction.image().cwiseAbs().maxCoeff(), 0.0);
        QVERIFY(!reconstruction.add_line(ny, 0, std::span<const std::complex<double>>(kspace.data(), static_cast<std::size_t>(nx))));
        QVERIFY(!reconstruction.add_line(0, 1, std::span<const std::complex<double>>(kspace.data(), static_cast<std::size_t>(nx))));
        QVERIFY(!reconstruction.add_line(0, 0, std::span<const std::complex<double>>(kspace.data(), static_cast<std::size_t>(nx - 1))));
    }
}

//=============================================================================================================

void TestEngineMRI::kernelCombinesCoils()
{
    // Two coils that see the centre of k-space with 3 and 4: a flat image of 5 / 64 combined
    KSpaceReconstruction reconstruction(8, 8, 2);
    QCOMPARE(reconstruction.coils(), Index{2});
    for (Index line = 0; line < 8; ++line) {
        std::vector<std::complex<double>> first(8);
        std::vector<std::complex<double>> second(8);
        if (line == 4) {
            first[4] = 3.0;
            second[4] = 4.0;
        }
        QVERIFY(reconstruction.add_line(line, 0, first));
        QVERIFY(reconstruction.add_line(line, 1, second));
        reconstruction.finish_line();
    }
    MatrixXd magnitude(8, 8);
    reconstruction.magnitude(magnitude);
    QVERIFY((magnitude.array() - 5.0 / 64.0).abs().maxCoeff() < 1e-15);
}

//=============================================================================================================

void TestEngineMRI::nodeReconstructsBlochsim()
{
    // Two images of a 24 matrix (the DFT) and of a 32 matrix (the FFT), through StreamSource and the node
    for (const int matrix : {24, 32}) {
        auto device = AcquisitionDevice::open(std::format("blochsim://?matrix={}&pacing=free&frames=2&motion=30:10", matrix));
        QVERIFY(device.hasValue());
        const SampleStream stream = device->findStream("kspace");
        auto reader = stream.reader(StreamReader::ReadMode::Lossless);
        QVERIFY(reader.hasValue());
        auto source = std::make_shared<StreamSource>(stream, nullptr, StreamSource::Settings{.gating = true, .low_latency = false});
        auto reconstruction = std::make_shared<MRIReconstructionStream>();
        NodeGraph graph;
        graph.add("kspace", source).add("image", reconstruction).connect("kspace", "image");
        auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
        QVERIFY(compiled.has_value());
        QCOMPARE(source->prepared_outputs().front().channels, Index{12});
        QCOMPARE(source->prepared_outputs().front().geometry.kind, SignalGeometryKind::KSpace);
        QVERIFY(device->start().ok());
        QVERIFY(BlockExecutor(*compiled).run());

        const auto n = static_cast<std::size_t>(matrix);
        const std::vector<std::complex<double>> all = read_kspace(*reader, 2 * n * n);
        QCOMPARE(all.size(), 2 * n * n);
        const std::vector<std::complex<double>> second(all.begin() + static_cast<std::ptrdiff_t>(n * n), all.end());
        MRIImageFrame frame;
        QVERIFY(reconstruction->latest(frame) > 0);
        QVERIFY(frame.complete);
        QCOMPARE(frame.frame, std::uint64_t{1});
        QCOMPARE(frame.lines, Index{matrix});
        const MatrixXcd expected = inverse_dft(second, matrix, matrix);
        QVERIFY2((frame.image - expected).cwiseAbs().maxCoeff() < 1e-9 * expected.cwiseAbs().maxCoeff(), qPrintable(QString::number(matrix)));
        QVERIFY((frame.magnitude - expected.cwiseAbs()).cwiseAbs().maxCoeff() < 1e-9 * expected.cwiseAbs().maxCoeff());

        // The head turned during the second image: the gradient monitor followed it, every line passed the check
        const MRIReconstructionStream::TrajectoryCheck check = reconstruction->trajectory_check();
        QCOMPARE(check.lines_verified, static_cast<std::uint64_t>(2 * n));
        QCOMPARE(check.lines_failed, std::uint64_t{0});
        QVERIFY(check.largest_error < 1e-3);
        QCOMPARE(reconstruction->frame_geometry().kind, SignalGeometryKind::ImageFrame);
        QCOMPARE(reconstruction->frame_geometry().shape[0], static_cast<std::uint32_t>(matrix));
        const auto summary = reconstruction->result_summary("image");
        QVERIFY(summary.has_value());
        QCOMPARE((*summary)["frame"].to_int(), 1);
        QCOMPARE((*summary)["fft"].to_bool(), matrix == 32);
        QCOMPARE((*summary)["lines_verified"].to_int(), 2 * matrix);
        // Every line was published: the growing image
        QCOMPARE((*summary)["version"].to_int(), 2 * matrix);
        QVERIFY(!reconstruction->result_summary("other").has_value());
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
    const MatrixXd rows = kspace_rows(kspace, 8, 8, 0.01, 3);
    MRIReconstructionStream node(MRIReconstructionStream::Settings{.publish_every_line = false, .trajectory_tolerance = 1e-3});
    SignalInfo sensors;
    sensors.channels = 12;
    sensors.sfreq = 800.0;
    QVERIFY(!node.prepare(std::vector<SignalInfo>{sensors}, 64).has_value());
    SignalInfo odd = kspace_signal(8, 8);
    odd.channels = 11;
    QVERIFY(!node.prepare(std::vector<SignalInfo>{odd}, 64).has_value());
    QVERIFY(node.prepare(std::vector<SignalInfo>{kspace_signal(8, 8)}, 64).has_value());
    // Blocks that split readouts
    const std::vector<BlockView> first{BlockView(rows.data(), rows.rows(), 30, 0, 800.0)};
    QVERIFY(node.process(first, {}).has_value());
    const std::vector<BlockView> rest{BlockView(rows.data() + 30 * rows.rows(), rows.rows(), 34, 30, 800.0)};
    QVERIFY(node.process(rest, {}).has_value());
    const MRIReconstructionStream::TrajectoryCheck check = node.trajectory_check();
    QCOMPARE(check.lines_verified, std::uint64_t{7});
    QCOMPARE(check.lines_failed, std::uint64_t{1});
    QVERIFY(std::abs(check.largest_error - 0.01) < 1e-12);
    MRIImageFrame frame;
    QCOMPARE(node.latest(frame), std::uint64_t{1});
    QVERIFY((frame.image - inverse_dft(kspace, 8, 8)).cwiseAbs().maxCoeff() < 1e-12);
    // Live parameters
    QCOMPARE(std::get<bool>(*node.parameter("publish_every_line")), false);
    auto change = node.stage_parameter("trajectory_tolerance", 0.1);
    QVERIFY(change.has_value() && *change);
    (*change)->commit();
    QCOMPARE(std::get<double>(*node.parameter("trajectory_tolerance")), 0.1);
    QVERIFY(!node.stage_parameter("other", 1.0).has_value());
    QCOMPARE(node.parameters().size(), std::size_t{2});
    QCOMPARE(node.published_results().front().kind, ResultKind::ImageFrame);
}

//=============================================================================================================

void TestEngineMRI::nodeIsAllocationFree()
{
    std::vector<std::complex<double>> kspace(32 * 32, std::complex<double>(1.0, 0.5));
    const MatrixXd rows = kspace_rows(kspace, 32, 32);
    MRIReconstructionStream node;
    QVERIFY(node.prepare(std::vector<SignalInfo>{kspace_signal(32, 32)}, 32).has_value());
    QVERIFY(node.spec().allocation_free);
    std::uint64_t allocations = 0;
    for (Index line = 0; line < 32; ++line) {
        const std::vector<BlockView> inputs{BlockView(rows.data() + line * 32 * rows.rows(), rows.rows(), 32, static_cast<std::uint64_t>(line * 32), 3200.0)};
        mne_test::AllocationScope scope;
        const bool processed = node.process(inputs, {}).has_value();
        allocations += scope.stop();
        QVERIFY(processed);
    }
    if constexpr (mne_test::kMallocCounted) {
        QCOMPARE(allocations, std::uint64_t{0});
    }
    MRIImageFrame frame;
    QCOMPARE(node.latest(frame), std::uint64_t{32});
    QVERIFY(frame.complete);
}

//=============================================================================================================

void TestEngineMRI::closedLoopOnTheEngine()
{
    // blochsim in lockstep: k-space -> reconstruction, its tracker -> motion correction, a synthetic EEG -> flip requests
    auto mr = AcquisitionDevice::open("blochsim://?matrix=24&pacing=lockstep&frames=1&motion=7:15&lockstep_timeout=5000");
    auto eeg = AcquisitionDevice::open("synthetic://?eeg=2&sfreq=1000&realtime=0&interval=0.1&targets=0&duration=2&seed=3");
    QVERIFY(mr.hasValue() && eeg.hasValue());
    auto rfCapture = mr->findStream("rf_capture").reader(StreamReader::ReadMode::Lossless);
    auto sequence = mr->findStream("sequence").reader(StreamReader::ReadMode::Lossless);
    QVERIFY(rfCapture.hasValue() && sequence.hasValue());
    const StreamSource::Settings gating{.gating = true, .low_latency = false};
    auto kspace = std::make_shared<StreamSource>(mr->findStream("kspace"), nullptr, gating);
    auto tracker = std::make_shared<StreamSource>(mr->findStream("tracker"), nullptr, gating);
    auto trigger = std::make_shared<StreamSource>(eeg->findStream("synthetic"), nullptr, gating);
    auto reconstruction = std::make_shared<MRIReconstructionStream>();
    SequenceFeedbackOutput::Settings flipSettings;
    flipSettings.trigger_channel = 2;
    auto flip = std::make_shared<SequenceFeedbackOutput>(mr->findStream("rf"), flipSettings);
    auto pose = std::make_shared<SequenceFeedbackOutput>(mr->findStream("pmc"), SequenceFeedbackOutput::Settings{});
    QCOMPARE(flip->spec().person_output, PersonOutput::Stimulation);
    QCOMPARE(pose->spec().person_output, PersonOutput::None);
    NodeGraph graph;
    graph.add("kspace", kspace).add("tracker", tracker).add("eeg", trigger);
    graph.add("image", reconstruction).add("flip", flip).add("pose", pose);
    graph.connect("kspace", "image").connect("eeg", "flip").connect("tracker", "pose");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 24});
    QVERIFY(compiled.has_value());
    QVERIFY(flip->controls_flip());
    QVERIFY(!pose->controls_flip());
    QVERIFY(eeg->start().ok());
    QVERIFY(mr->start().ok());
    QVERIFY(BlockExecutor(*compiled).run());

    // The first standard of the oddball comes after 100 to 110 ms: from the next TRs on the sequence plays 30 degrees
    const std::vector<double> played = read_doubles(*sequence, 24, 8);
    QCOMPARE(played.size(), std::size_t{24 * 8});
    QVERIFY(flip->triggers() >= 1);
    std::size_t firstBoost = 24;
    for (std::size_t tr = 0; tr < 24; ++tr) {
        if (std::abs(played[tr * 8] - 30.0) < 1e-9 && firstBoost == 24) {
            firstBoost = tr;
        }
        QCOMPARE(played[tr * 8], firstBoost <= tr ? 30.0 : 15.0);      // latched
        QCOMPARE(played[tr * 8 + 7], 0.0);                             // never late in lockstep
        QCOMPARE(std::abs(played[tr * 8 + 5] - 15.0) < 1e-9, tr >= 7); // the axes follow the head from TR 7 on
    }
    QVERIFY2(firstBoost >= 10 && firstBoost <= 13, qPrintable(QString::number(firstBoost)));
    const std::vector<double> recorded = read_doubles(*rfCapture, 24, 2);
    QCOMPARE(recorded.size(), std::size_t{48});
    QCOMPARE(recorded[firstBoost * 2 + 1], 30.0);
    QCOMPARE(reconstruction->trajectory_check().lines_verified, std::uint64_t{24});
}

//=============================================================================================================

void TestEngineMRI::registryCreatesNodes()
{
    const NodeRegistry& registry = NodeRegistry::instance();
    QVERIFY(registry.has_node("mri_reconstruction_stream"));
    QVERIFY(registry.has_node("sequence_feedback_output"));
    QCOMPARE(registry.parameters("mri_reconstruction_stream").size(), std::size_t{2});
    QCOMPARE(registry.parameters("sequence_feedback_output").size(), std::size_t{3});
    JSONObject reconstructionAttributes;
    reconstructionAttributes.insert("publish_every_line", false);
    auto reconstruction = registry.create("mri_reconstruction_stream", reconstructionAttributes);
    QVERIFY(reconstruction.has_value());
    QCOMPARE((*reconstruction)->spec().type, std::string("mri_reconstruction_stream"));
    JSONObject negative;
    negative.insert("trajectory_tolerance", -1.0);
    QVERIFY(!registry.create("mri_reconstruction_stream", negative).has_value());
    JSONObject feedbackAttributes;
    feedbackAttributes.insert("uri", "blochsim://?matrix=8&pacing=free&frames=1");
    feedbackAttributes.insert("stream", "rf");
    feedbackAttributes.insert("trigger_channel", 0);
    auto feedback = registry.create("sequence_feedback_output", feedbackAttributes);
    QVERIFY(feedback.has_value());
    QCOMPARE((*feedback)->spec().person_output, PersonOutput::Stimulation);
    QVERIFY(!registry.create("sequence_feedback_output", JSONObject()).has_value());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineMRI)
#include "test_engine_mri.moc"
