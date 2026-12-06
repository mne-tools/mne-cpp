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
 * KSpaceReconstruction without the engine). With MNE_CPP_FIGURE_DIR set, the three images are written as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/engine/engine.h>
#include <mne/mri/mri.h>
#include <mne/viz/viz.h>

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
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace std::chrono_literals;

namespace
{

constexpr int kMatrix = 32;
constexpr std::size_t kTRs = kMatrix;

/** What one scan gave. */
struct ScanResult
{
    MatrixXd image;             // magnitude of the engine's reconstruction
    MatrixXd direct;            // magnitude reconstructed from the readouts without the engine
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
MatrixXd reconstruct_directly(StreamReader& reader, MRReadoutDecoder& decoder)
{
    //! [acq_mri_readout]
    // Every readout as rows: real and imaginary part of the coil, then kx, ky, kz in cycles per field of view, ...
    MatrixXd rows(static_cast<Index>(decoder.rows()), kMatrix);
    //! [acq_mri_readout]
    //! [mri_kspace_reconstruction]
    KSpaceReconstruction reconstruction(kMatrix, kMatrix);
    std::vector<std::complex<double>> line(kMatrix);
    for (std::size_t tr = 0; tr < kTRs; ++tr) {
        auto view = reader.acquire(kMatrix, 10s, kMatrix);
        if (!view || !decoder.decode(*view, StridedMatrixRef<double>::columnMajor(rows.data(), decoder.rows(), kMatrix)).ok()) {
            return {};
        }
        static_cast<void>(reader.release(*view));
        for (Index s = 0; s < kMatrix; ++s) {
            line[static_cast<std::size_t>(s)] = {rows(0, s), rows(1, s)};
        }
        const auto ky = static_cast<Index>(std::llround(rows(3, 0) + 0.5 * kMatrix));
        reconstruction.add_line(ky, 0, line);
        reconstruction.finish_line();
    }
    MatrixXd magnitude(kMatrix, kMatrix);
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
    result.image = frame.magnitude;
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
double fidelity(const MatrixXd& a, const MatrixXd& b)
{
    const ArrayXXd da = a.array() - a.mean();
    const ArrayXXd db = b.array() - b.mean();
    return (da * db).sum() / std::sqrt((da * da).sum() * (db * db).sum());
}

/** The three images side by side, rows from the top, for an ImagePlot. */
std::vector<double> montage(const std::vector<const MatrixXd*>& images, int gap)
{
    const int width = static_cast<int>(images.size()) * kMatrix + (static_cast<int>(images.size()) - 1) * gap;
    std::vector<double> values(static_cast<std::size_t>(width * kMatrix), 0.0);
    for (std::size_t i = 0; i < images.size(); ++i) {
        const MatrixXd& image = *images[i];
        const double top = image.maxCoeff();
        for (int y = 0; y < kMatrix; ++y) {
            for (int x = 0; x < kMatrix; ++x) {
                // y runs from posterior to anterior; the figure shows anterior on top
                const int column = static_cast<int>(i) * (kMatrix + gap) + x;
                values[static_cast<std::size_t>((kMatrix - 1 - y) * width + column)] = image(y, x) / top;
            }
        }
    }
    return values;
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
    const double direct = (closed.image - closed.direct).cwiseAbs().maxCoeff() / closed.image.maxCoeff();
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
    plot.set_data(kMatrix, 3 * kMatrix + 2 * gap, montage({&still.image, &closed.image, &open.image}, gap));
    plot.set_colormap("Bone");
    plot.set_color_range(0.0, 1.0);
    plot.set_title("still head | closed loop | motion not corrected");
    plot.set_colorbar_label("|image| / max");
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(plot.render(900, 340, metrics, viz::Font{"", 0.0, 13.0}), "closed_loop_mri",
                            std::format("Live reconstructions (MRIReconstructionStream) of blochsim:// with a still head, with the head turning by 12 "
                                        "degrees at TR 12 and the sequence following the tracker (fidelity {:.4f}), and without the correction "
                                        "({:.4f}); the EEG trigger raised the flip angle to 30 degrees from TR {} on.",
                                        closedFidelity, openFidelity, firstBoost + 1));

    std::println("{}", ok ? "all checks passed" : "checks FAILED");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
