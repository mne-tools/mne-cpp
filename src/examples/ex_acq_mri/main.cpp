//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Closed-loop MRI on the libraries: blochsim:// -> MRIReconstructionStream, tracker and EEG trigger -> sequence feedback.
 *
 * The library path of ex_mri_closed_loop. The Bloch-simulated scanner blochsim:// of mne_acq plays a FLASH sequence
 * on a brain phantom whose head turns by 12 degrees at TR 12; its k-space readouts reach the engine through a
 * StreamSource and are reconstructed line by line by an MRIReconstructionStream, which also checks every readout's
 * trajectory against the gradient monitor. Two SequenceFeedbackOutput nodes close the loop: one sends the pose of the
 * scanner's head tracker back to the sequence (prospective motion correction), the other turns the first trigger of a
 * synthetic EEG (synthetic://) into a request for a 30 degree flip angle, an output to a person (MR transmit). The
 * scanner runs in lockstep, so the result does not depend on the speed of the machine. The scan runs with a still
 * head, with the closed loop and with the motion correction off; the example checks that the corrected image matches
 * the still head and the uncorrected one does not, that the flip angle rose after the trigger, that every trajectory
 * was verified, and that the engine's image equals one reconstructed directly from the readouts (MRReadoutDecoder and
 * KSpaceReconstruction without the engine). Then real-time fMRI: a simulated scanner exports a block-design run of
 * BOLD volumes as Siemens mosaics (write_dicom() of mne_io) into a folder while a VolumeFolderSource streams them, one
 * volume per sample with its geometry and acquisition time; the example checks that the task region lights up. With
 * MNE_CPP_FIGURE_DIR set, the three MR images and the fMRI activation are written as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/engine/engine.h>
#include <mne/io/io.h>
#include <mne/math/math.h>
#include <mne/mri/mri.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <numeric>
#include <print>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

constexpr int kMatrix = 32;
constexpr std::size_t kTRs = kMatrix;

/** What one scan gave. */
struct ScanResult
{
    Matrix<double> image;       // magnitude of the engine's reconstruction
    Matrix<double> direct;      // magnitude reconstructed from the readouts without the engine
    std::vector<double> flip;   // flip angle played per TR
    std::vector<double> yaw;    // yaw of the gradient axes per TR
    std::uint64_t verified = 0; // readouts whose trajectory passed the check
    std::uint64_t triggers = 0; // EEG triggers the flip controller saw
    std::uint64_t late = 0;     // TRs whose feedback came late
    bool completed = false;
};

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

/** Reads @p count Float64 samples of @p channels channels. */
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

/** Reconstructs the readouts of @p reader without the engine: decoded into rows, then line by line. */
Matrix<double> reconstruct_directly(StreamReader& reader, MRReadoutDecoder& decoder)
{
    //! [acq_mri_readout]
    // Every readout as rows: real and imaginary part of the coil, then kx, ky, kz in cycles per field of view, ...
    Matrix<double> rows(decoder.rows(), kMatrix);
    //! [acq_mri_readout]
    //! [mri_kspace_reconstruction]
    KSpaceReconstruction reconstruction(kMatrix, kMatrix);
    std::vector<std::complex<double>> line(kMatrix);
    for (std::size_t tr = 0; tr < kTRs; ++tr) {
        auto view = reader.acquire(kMatrix, 10s, kMatrix);
        if (!view || !decoder.decode(*view, StridedMatrixRef<double>::columnMajor(rows.data_handle(), decoder.rows(), kMatrix)).ok()) {
            return {};
        }
        static_cast<void>(reader.release(*view));
        for (std::size_t s = 0; s < kMatrix; ++s) {
            line[s] = {rows[0, s], rows[1, s]};
        }
        const auto ky = static_cast<std::ptrdiff_t>(std::llround(rows[3, 0] + 0.5 * kMatrix));
        if (!reconstruction.add_line(ky, 0, line)) {
            return {};
        }
        reconstruction.finish_line();
    }
    Matrix<double> magnitude(kMatrix, kMatrix);
    reconstruction.magnitude(magnitude);
    //! [mri_kspace_reconstruction]
    return magnitude;
}

/** One scan of 32 TRs in lockstep, with or without head motion and its correction. */
ScanResult scan(bool head_moves, bool correct_motion)
{
    ScanResult result;
    std::string uri = std::format("blochsim://?matrix={}&pacing=lockstep&frames=1&seed=5&lockstep_timeout=5000", kMatrix);
    if (head_moves) {
        uri += "&motion=12:12";
    }
    auto mr = AcquisitionDevice::open(uri);
    auto eeg = AcquisitionDevice::open("synthetic://?eeg=2&sfreq=1000&realtime=0&interval=0.15&targets=0&duration=2&seed=11");
    if (!mr || !eeg) {
        return result;
    }
    auto sequence = mr->findStream("sequence").reader(StreamReader::ReadMode::Lossless);
    auto readouts = mr->findStream("kspace").reader(StreamReader::ReadMode::Lossless);
    MRReadoutDecoder decoder(*mr->findStream("kspace").info());
    if (!sequence || !readouts || !decoder.isValid()) {
        return result;
    }

    //! [engine_mri_reconstruction]
    // k-space as the engine sees it: coils and trajectory as rows; the node publishes the image after every line
    const StreamSource::Settings gating{.gating = true, .low_latency = false};
    auto kspace = std::make_shared<StreamSource>(mr->findStream("kspace"), nullptr, gating);
    auto reconstruction = std::make_shared<MRIReconstructionStream>();
    //! [engine_mri_reconstruction]

    //! [engine_sequence_feedback]
    // The head pose of the scanner's tracker back to the sequence, and the EEG trigger (row 2, STI 014) as a flip request
    auto tracker = std::make_shared<StreamSource>(mr->findStream("tracker"), nullptr, gating);
    auto trigger = std::make_shared<StreamSource>(eeg->findStream("synthetic"), nullptr, gating);
    SequenceFeedbackOutput::Settings poseSettings;
    poseSettings.correct_motion = correct_motion;
    auto pose = std::make_shared<SequenceFeedbackOutput>(mr->findStream("pmc"), poseSettings);
    SequenceFeedbackOutput::Settings flipSettings;
    flipSettings.trigger_channel = 2;
    flipSettings.flip_deg = 30.0;
    auto flip = std::make_shared<SequenceFeedbackOutput>(mr->findStream("rf"), flipSettings);
    //! [engine_sequence_feedback]

    NodeGraph graph;
    graph.add("kspace", kspace).add("tracker", tracker).add("eeg", trigger);
    graph.add("image", reconstruction).add("pose", pose).add("flip", flip);
    graph.connect("kspace", "image").connect("tracker", "pose").connect("eeg", "flip");
    auto compiled = CompiledGraph::compile(graph, {.block_size = kMatrix});
    if (!compiled) {
        std::println(stderr, "the graph does not compile: {}", compiled.error().message);
        return result;
    }
    if (!eeg->start().ok() || !mr->start().ok() || !BlockExecutor(*compiled).run()) {
        return result;
    }

    MRIImageFrame frame;
    const std::vector<double> played = read_doubles(*sequence, kTRs, 8);
    if (reconstruction->latest(frame) == 0 || !frame.complete || played.size() != kTRs * 8) {
        return result;
    }
    result.image = std::move(frame.magnitude);
    result.direct = reconstruct_directly(*readouts, decoder);
    for (std::size_t tr = 0; tr < kTRs; ++tr) {
        result.flip.push_back(played[tr * 8]);
        result.yaw.push_back(played[tr * 8 + 5]);
        result.late += played[tr * 8 + 7] > 0.5 ? 1 : 0;
    }
    result.verified = reconstruction->trajectory_check().lines_verified;
    result.triggers = flip->triggers();
    result.completed = result.direct.size() == result.image.size();
    return result;
}

/** The normalised cross-correlation of two images, 1 when they agree up to a scale. */
double fidelity(MatrixView<const double> a, MatrixView<const double> b)
{
    const std::span first(a.data_handle(), a.size());
    const std::span second(b.data_handle(), b.size());
    const double meanA = std::accumulate(first.begin(), first.end(), 0.0) / static_cast<double>(first.size());
    const double meanB = std::accumulate(second.begin(), second.end(), 0.0) / static_cast<double>(second.size());
    double aa = 0.0;
    double bb = 0.0;
    double ab = 0.0;
    for (std::size_t i = 0; i < first.size(); ++i) {
        const double da = first[i] - meanA;
        const double db = second[i] - meanB;
        aa += da * da;
        bb += db * db;
        ab += da * db;
    }
    return ab / std::sqrt(aa * bb);
}

/** The three images side by side, rows from the top, for an ImagePlot. */
std::vector<double> montage(const std::vector<MatrixView<const double>>& images, int gap)
{
    const int width = static_cast<int>(images.size()) * kMatrix + (static_cast<int>(images.size()) - 1) * gap;
    std::vector<double> values(static_cast<std::size_t>(width * kMatrix), 0.0);
    for (std::size_t i = 0; i < images.size(); ++i) {
        const auto image = images[i];
        const double top = std::ranges::max(std::span(image.data_handle(), image.size()));
        for (int y = 0; y < kMatrix; ++y) {
            for (int x = 0; x < kMatrix; ++x) {
                // y runs from posterior to anterior; the figure shows anterior on top
                const int column = static_cast<int>(i) * (kMatrix + gap) + x;
                const int at = (kMatrix - 1 - y) * width + column;
                values[static_cast<std::size_t>(at)] = image[static_cast<std::size_t>(y), static_cast<std::size_t>(x)] / top;
            }
        }
    }
    return values;
}

constexpr std::uint32_t kFmriX = 16;
constexpr std::uint32_t kFmriY = 16;
constexpr std::uint32_t kFmriZ = 6;
constexpr int kFmriVolumes = 16;

/** Whether voxel (x, y, z) lies in the region that answers the task. */
bool in_task_region(std::uint32_t x, std::uint32_t y, std::uint32_t z)
{
    const double dx = static_cast<double>(x) - 10.0;
    const double dy = static_cast<double>(y) - 7.0;
    const double dz = static_cast<double>(z) - 3.0;
    return dx * dx + dy * dy + dz * dz <= 9.0;
}

/** Whether volume @p v lies in a task block: 4 volumes of rest, then 4 of task. */
bool task_block(int v)
{
    return v % 8 >= 4;
}

/** Volume @p v of a block-design BOLD run as a Siemens mosaic of 3 x 3 tiles: 1000 at rest, +40 in the region during the task. */
DICOMImage bold_mosaic(int v)
{
    //! [io_dicom_write]
    DICOMImage image;
    image.mosaic_images = kFmriZ; // six 16 x 16 slices tiled 3 x 3 into one 48 x 48 image, as a Siemens scanner exports them
    image.rows = static_cast<std::uint16_t>(3 * kFmriY);
    image.columns = static_cast<std::uint16_t>(3 * kFmriX);
    image.pixel_spacing = {3.0, 3.0};
    image.slice_thickness = 4.0;
    image.image_position = std::array<double, 3>{-72.0, -72.0, -10.0};
    image.image_orientation = std::array<double, 6>{1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    image.repetition_time = 1000.0;
    image.acquisition_number = v + 1;
    image.acquisition_time = 9.0 * 3600.0 + v; // 09:00:00 plus one TR per volume
    image.pixels.assign(std::size_t{image.rows} * image.columns, 0.0F);
    //! [io_dicom_write]
    std::mt19937 noise(static_cast<std::uint32_t>(v));
    std::uniform_int_distribution<int> jitter(-2, 2);
    for (std::uint32_t z = 0; z < kFmriZ; ++z) {
        for (std::uint32_t y = 0; y < kFmriY; ++y) {
            for (std::uint32_t x = 0; x < kFmriX; ++x) {
                const double bold = 1000.0 + (task_block(v) && in_task_region(x, y, z) ? 40.0 : 0.0) + jitter(noise);
                const std::size_t row = (z / 3) * kFmriY + y;
                image.pixels[row * image.columns + (z % 3) * kFmriX + x] = static_cast<float>(bold);
            }
        }
    }
    return image;
}

/** Real-time fMRI by folder watch: a simulated scanner exports volumes while a VolumeFolderSource streams them. */
bool real_time_fmri()
{
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::temp_directory_path(error) / std::format("ex_acq_mri_{}", std::random_device()());
    std::filesystem::create_directories(folder, error);
    if (error || !write_dicom(folder / "bold_000.dcm", bold_mosaic(0))) {
        return expect(false, "the scanner exports its first volume");
    }

    //! [engine_volume_folder_source]
    // The folder the scanner exports into: every new volume one sample of a volume signal, at 1 / TR
    VolumeFolderSource::Settings settings;
    settings.folder = folder;
    settings.volumes = kFmriVolumes;
    settings.poll = 10ms;
    auto source = VolumeFolderSource::open(settings);
    //! [engine_volume_folder_source]
    if (!source || !(*source)->prepare({}, 1)) {
        std::filesystem::remove_all(folder, error);
        return expect(false, "the folder watch opens on the first volume");
    }
    std::thread scanner([&folder] {
        for (int v = 1; v < kFmriVolumes; ++v) {
            std::this_thread::sleep_for(15ms);
            static_cast<void>(write_dicom(folder / std::format("bold_{:03}.dcm", v), bold_mosaic(v)));
        }
    });
    const SignalGeometry& geometry = (*source)->geometry();
    const std::size_t voxels = geometry.voxel_count();
    std::vector<double> volume(voxels);
    const std::vector<BlockWriteView> outputs{BlockWriteView(volume.data(), static_cast<std::ptrdiff_t>(voxels), 1, 0, 1.0 / (*source)->repetition_time())};
    std::vector<double> task(voxels);
    std::vector<double> rest(voxels);
    int delivered = 0;
    std::vector<double> times;
    while ((*source)->acquire(5s) && (*source)->process({}, outputs)) {
        auto& average = task_block(delivered) ? task : rest;
        for (std::size_t i = 0; i < voxels; ++i) {
            average[i] += volume[i] / (kFmriVolumes / 2.0);
        }
        times.push_back((*source)->volume_record(static_cast<std::uint64_t>(delivered))->acquisition_time.value_or(0.0));
        ++delivered;
    }
    scanner.join();
    std::filesystem::remove_all(folder, error);

    const auto contrast = [&](std::size_t i) {
        return task[i] - rest[i];
    };
    double inside = 0.0;
    double outside = 0.0;
    int insideCount = 0;
    for (std::uint32_t z = 0; z < kFmriZ; ++z) {
        for (std::uint32_t y = 0; y < kFmriY; ++y) {
            for (std::uint32_t x = 0; x < kFmriX; ++x) {
                const double value = contrast((z * kFmriY + y) * kFmriX + x);
                const bool region = in_task_region(x, y, z);
                inside += region ? value : 0.0;
                outside = region ? outside : std::max(outside, std::abs(value));
                insideCount += region ? 1 : 0;
            }
        }
    }
    inside /= insideCount;
    std::println("  real-time fMRI: {} volumes of {}x{}x{} at TR {:.1f} s from the folder, task - rest {:.1f} in the region, at most {:.1f} outside",
                 delivered, geometry.shape[0], geometry.shape[1], geometry.shape[2], (*source)->repetition_time(), inside, outside);
    bool ok = expect(delivered == kFmriVolumes && geometry.kind == SignalGeometryKind::Volume && geometry.shape[2] == kFmriZ && (*source)->lost_samples() == 0,
                     "every exported volume arrived once, with its geometry");
    ok = expect(std::ranges::is_sorted(times) && times.back() - times.front() == kFmriVolumes - 1.0, "the volumes carry their acquisition times") && ok;
    ok = expect(inside > 35.0 && outside < 5.0, "the task region lights up in the block design") && ok;

    // The activation in the middle slice, rows from the top
    std::vector<double> slice(kFmriX * kFmriY);
    for (std::uint32_t y = 0; y < kFmriY; ++y) {
        for (std::uint32_t x = 0; x < kFmriX; ++x) {
            slice[(kFmriY - 1 - y) * kFmriX + x] = contrast((3 * kFmriY + y) * kFmriX + x);
        }
    }
    viz::ImagePlot plot;
    plot.set_data(kFmriY, kFmriX, std::move(slice));
    plot.set_colormap("hot");
    plot.set_color_range(0.0, 45.0);
    plot.set_title("task - rest, slice 4 of the real-time fMRI run");
    plot.set_colorbar_label("BOLD difference");
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(plot.render(520, 460, metrics, viz::Font{"", 0.0, 13.0}), "rt_fmri_activation",
                            std::format("Real-time fMRI by folder watch: {} Siemens mosaics exported by a simulated scanner into a folder, streamed by "
                                        "VolumeFolderSource while they were written; the block-design contrast in the middle slice.",
                                        delivered));
    return ok;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    static_cast<void>(register_blochsim_scheme());
    std::println("Closed-loop MRI on the libraries: blochsim:// FLASH, matrix {}, the head turns by 12 deg at TR 12, an EEG trigger asks for 30 deg", kMatrix);

    const ScanResult still = scan(false, true);
    const ScanResult closed = scan(true, true);
    const ScanResult open = scan(true, false);
    bool ok = true;
    for (const auto& [result, name] : {std::pair{&still, "still head"}, std::pair{&closed, "closed loop"}, std::pair{&open, "motion not corrected"}}) {
        ok = expect(result->completed && result->verified == kTRs && result->late == 0,
                    std::format("{}: {} TRs, {} trajectories verified, no late feedback", name, kTRs, result->verified)) &&
            ok;
    }
    if (!ok) {
        return EXIT_FAILURE;
    }
    std::size_t firstBoost = kTRs;
    for (std::size_t tr = 0; tr < kTRs && firstBoost == kTRs; ++tr) {
        firstBoost = std::abs(closed.flip[tr] - 30.0) < 1e-9 ? tr : kTRs;
    }
    const double closedFidelity = fidelity(closed.image, still.image);
    const double openFidelity = fidelity(open.image, still.image);
    const std::span pixels(closed.image.data_handle(), closed.image.size());
    double difference = 0.0;
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        difference = std::max(difference, std::abs(pixels[i] - closed.direct.data_handle()[i]));
    }
    const double direct = difference / std::ranges::max(pixels);
    std::println("  EEG trigger: {} trigger(s), flip angle 30 deg from TR {} on", closed.triggers, firstBoost + 1);
    std::println("  motion correction: the gradient axes turned by {:.1f} deg from TR 13 on", closed.yaw[12]);
    std::println("  fidelity against the still head: {:.4f} with prospective correction, {:.4f} without", closedFidelity, openFidelity);
    std::println("  the engine's image and the one reconstructed directly differ by {:.1e} of the peak", direct);

    ok = expect(closed.triggers >= 1 && firstBoost > 10 && firstBoost < kTRs && std::abs(closed.flip[firstBoost - 1] - 15.0) < 1e-9, "the EEG trigger raised the flip angle") && ok;
    ok = expect(std::abs(closed.yaw[12] - 12.0) < 1e-9 && std::abs(open.yaw[12]) < 1e-9, "the closed loop turned the gradient axes with the head") && ok;
    ok = expect(closedFidelity > 0.99 && openFidelity < closedFidelity, "the corrected image matches the still head, the uncorrected one does not") && ok;
    ok = expect(direct < 1e-12, "MRIReconstructionStream equals KSpaceReconstruction on the decoded readouts") && ok;

    const int gap = 4;
    viz::ImagePlot plot;
    plot.set_data(kMatrix, 3 * kMatrix + 2 * gap, montage({still.image, closed.image, open.image}, gap));
    plot.set_colormap("bone");
    plot.set_color_range(0.0, 1.0);
    plot.set_title("still head | closed loop | motion not corrected");
    plot.set_colorbar_label("|image| / max");
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(plot.render(900, 340, metrics, viz::Font{"", 0.0, 13.0}), "closed_loop_mri",
                            std::format("Live reconstructions (MRIReconstructionStream) of blochsim:// with a still head, with the head turning by 12 "
                                        "degrees at TR 12 and the sequence following the tracker (fidelity {:.4f}), and without the correction "
                                        "({:.4f}); the EEG trigger raised the flip angle to 30 degrees from TR {} on.",
                                        closedFidelity, openFidelity, firstBoost + 1));

    ok = real_time_fmri() && ok;

    std::println("{}", ok ? "all checks passed" : "checks FAILED");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
