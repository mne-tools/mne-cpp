//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    DSP Maxwell filtering: SSS, bad-channel detection, movement compensation, fine calibration and cHPI removal.
 *
 * Uses the 306-channel recording of the MNE-CPP test data with its sensors (accurate coil definitions), head
 * position and head shape (the expansion origin). A field made of internal multipole moments and one of external
 * moments check that SSS keeps the first and removes the second; find_bad_channels_maxwell finds the noisy
 * MEG 2443 of the sample data; movement compensation at the recorded head position equals SSS; annotate_movement
 * marks a fast head turn; reconstruct_proj restores much of the internal field that the SSP projectors remove. Exits
 * non-zero on any mismatch. With MNE_CPP_FIGURE_DIR set, traces before and after SSS and the bad-channel scores are written
 * there as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <numeric>
#include <print>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr double kPi = 3.14159265358979323846;

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y). */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    const viz::Affine2D shift = viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * Raw traces as the raw browser draws them (bad channels red, annotations as spans, events as lines), without the
 * grid, with the channel names on the left, a title above and the time in seconds below.
 */
viz::DisplayList trace_panel(const std::string& title, const MatrixXd& data, double sfreq, const std::vector<viz::TraceBuffer::ChannelSpec>& channels,
                             const std::vector<viz::TraceView::Annotation>& spans, const viz::TraceMarkers& markers, double width,
                             double height, const viz::TextMetrics& metrics, const viz::Font& font)
{
    const double line = metrics.height(font);
    double nameWidth = 0.0;
    for (const viz::TraceBuffer::ChannelSpec& channel : channels) {
        nameWidth = std::max(nameWidth, metrics.advance(font, channel.name) + 16.0);
    }
    const double top = 2 * line + 8;
    const double traceWidth = std::floor(width - nameWidth - 16);
    const double traceHeight = std::floor(height - top - 2 * line - 18);

    viz::TraceBuffer buffer;
    buffer.set_channels(channels);
    buffer.set_sample_rate(static_cast<float>(sfreq));
    buffer.set_detrend(viz::Detrend::Mean);
    buffer.set_data(data, 0);
    viz::TraceView view;
    view.set_source(&buffer);
    view.set_view_size(static_cast<int>(traceWidth), static_cast<int>(traceHeight));
    view.set_sfreq(sfreq);
    view.set_first_file_sample(0);
    view.set_last_file_sample(static_cast<int>(data.cols()) - 1);
    view.set_samples_per_pixel(static_cast<double>(data.cols()) / traceWidth);
    view.set_scroll_sample(0.0);
    view.set_visible_channel_count(static_cast<int>(channels.size()));
    view.set_annotations(spans);
    viz::TraceStyle style;
    style.background = viz::Color::white();
    style.show_clipping = false;
    style.grid = false;
    viz::Canvas traces(traceWidth, traceHeight, viz::Color::white());
    viz::draw_trace_figure(traces, metrics, font, view, buffer, markers, style);

    viz::Canvas canvas(width, height, viz::Color::white());
    canvas.set_antialiasing(true);
    viz::Font titleFont = font;
    titleFont.pixel_size *= 1.25;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.draw_text(viz::Rect{0, 4, width, top - 4}, viz::Align::Center, title);
    canvas.set_font(font);
    const double lane = traceHeight / static_cast<double>(channels.size());
    for (std::size_t row = 0; row < channels.size(); ++row) {
        canvas.set_pen(channels[row].bad ? viz::Color{200, 0, 0} : viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{0, top + (static_cast<double>(row) + 0.5) * lane - line, nameWidth - 8, 2 * line},
                         viz::Align::Right | viz::Align::VCenter, channels[row].name);
    }
    canvas.set_pen(viz::Color{51, 51, 51});
    const double seconds = static_cast<double>(data.cols()) / sfreq;
    for (const double t : viz::nice_ticks(0.0, seconds, 10)) {
        if (t < 0.0 || t > seconds) {
            continue;
        }
        const double x = nameWidth + t / seconds * traceWidth;
        canvas.draw_line({x, top + traceHeight}, {x, top + traceHeight + 4});
        canvas.draw_text(viz::Rect{x - 50, top + traceHeight + 6, 100, line}, viz::Align::HCenter | viz::Align::Top, viz::tick_label(t));
    }
    canvas.draw_text(viz::Rect{nameWidth, height - line - 4, traceWidth, line}, viz::Align::Center, "time (s)");
    viz::DisplayList figure = canvas.take();
    place(figure, traces.take(), nameWidth, top);
    viz::Canvas frame(width, height);
    frame.set_pen(viz::Pen{{136, 136, 136}, 1});
    frame.draw_rect(viz::Rect{nameWidth, top, traceWidth, traceHeight});
    place(figure, frame.take(), 0.0, 0.0);
    return figure;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves
    CommandLineParser parser;
    parser.add_option({{"raw"}, "Raw <file>.", "file", appDir + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"});
    parser.process(argc, argv, "ex_dsp_maxwell", MNE_CPP_VERSION);
    const Raw raw = read_raw_fif(parser.value("raw")).value();
    Info info = raw.info;
    bool ok = info.nchan > 0;

    //! [sss_usage]
    MaxwellFilter::Params params;                                                           // internal order 8, external order 3, origin fitted to the head shape
    const Expected<MaxwellFilter::Basis> basis = MaxwellFilter::computeBasis(info, params); // reusable for every buffer
    //! [sss_usage]
    ok &= expect(basis.has_value(), basis ? std::format("SSS basis: {} internal and {} external moments, condition {:.0f}, origin ({:.1f}, {:.1f}, {:.1f}) mm", basis->n_use_in, basis->S_decomp.cols() - basis->n_use_in, basis->condition, 1e3 * basis->origin.x(), 1e3 * basis->origin.y(), 1e3 * basis->origin.z()) : std::string(basis.error().what()));
    if (!basis) {
        return EXIT_FAILURE;
    }
    const std::vector<int>& meg = basis->meg_picks;

    // A field of internal moments (as from inside the head) and one of external moments (from far away)
    VectorXd internal = VectorXd::Zero(basis->S_decomp.cols());
    VectorXd external = VectorXd::Zero(basis->S_decomp.cols());
    internal.head(8).setConstant(1e-9);
    external.tail(basis->S_decomp.cols() - basis->n_use_in).setConstant(3e-9);
    const VectorXd brain = basis->S_decomp_full * internal;
    const VectorXd noise = basis->S_decomp_full * external;
    MatrixXd data = MatrixXd::Zero(info.nchan, 2);
    for (int k = 0; k < std::ssize(meg); ++k) {
        data(meg[k], 0) = brain(k);
        data(meg[k], 1) = noise(k);
    }

    //! [sss_apply]
    const MatrixXd cleaned = MaxwellFilter::apply(data, *basis); // MEG rows replaced by their internal-space reconstruction
    //! [sss_apply]
    MatrixXd megIn(meg.size(), 2);
    MatrixXd megOut(meg.size(), 2);
    for (int k = 0; k < std::ssize(meg); ++k) {
        megIn.row(k) = data.row(meg[k]);
        megOut.row(k) = cleaned.row(meg[k]);
    }
    const double keptBrain = (megOut.col(0) - megIn.col(0)).norm() / megIn.col(0).norm();
    const double keptNoise = megOut.col(1).norm() / megIn.col(1).norm();
    ok &= expect(meg.size() == 306 && keptBrain < 1e-6 && keptNoise < 1e-6,
                 std::format("SSS keeps the internal field (error {:.3g}) and removes the external one (residual {:.3g})", keptBrain, keptNoise));

    //! [reconstruct_proj_usage]
    Info projected = info;                                                                 // the three PCA projectors of the empty room and the EEG reference
    MatrixXd field = data.leftCols(1);                                                     // the internal field
    const Expected<std::vector<std::string>> rebuilt = reconstruct_proj(projected, field); // projected, then mapped back through a spherical head
    //! [reconstruct_proj_usage]
    Info active = info;
    Projection::activate_projs(active.projs);
    const MatrixXd projectorOnly = ssp_projector(active) * data.leftCols(1);
    double projectedError = 0.0;
    double rebuiltError = 0.0;
    for (int k = 0; k < std::ssize(meg); ++k) {
        projectedError += std::pow(projectorOnly(meg[k], 0) - brain(k), 2);
        rebuiltError += std::pow(field(meg[k], 0) - brain(k), 2);
    }
    projectedError = std::sqrt(projectedError) / brain.norm();
    rebuiltError = std::sqrt(rebuiltError) / brain.norm();
    ok &= expect(rebuilt && rebuilt->size() == meg.size() - 1 + 59 && rebuiltError < projectedError,
                 std::format("reconstruct_proj of the internal field: {} channels, error {:.3g} after the projectors, {:.3g} after the reconstruction", rebuilt ? rebuilt->size() : 0, projectedError, rebuiltError));

    //! [reconstruct_proj_forward_usage]
    Forward internalModel;                                      // a gain matrix: the field of the internal moments up to order 3 (15)
    internalModel.sol.data = basis->S_decomp_full.leftCols(15); // one row per MEG channel
    for (const int channel : meg) {
        internalModel.sol.row_names.push_back(info.ch_names[channel]);
    }
    std::vector<Projection> pca(info.projs.begin(), info.projs.begin() + 3); // the empty-room projectors, which leave the EEG alone
    ReconstructionRank rank;
    rank.ranks["meg"] = 15; // the dimension of that field; the Gram matrix of more moments is too ill-conditioned
    Info projectedByForward = info;
    MatrixXd fieldByForward = data.leftCols(1);
    const Expected<std::vector<std::string>> rebuiltByForward = reconstruct_proj(projectedByForward, fieldByForward, internalModel, pca, rank);
    //! [reconstruct_proj_forward_usage]
    double forwardError = 0.0;
    for (int k = 0; k < std::ssize(meg); ++k) {
        forwardError += std::pow(fieldByForward(meg[k], 0) - brain(k), 2);
    }
    forwardError = std::sqrt(forwardError) / brain.norm();
    ok &= expect(rebuiltByForward && rebuiltByForward->size() == meg.size() - 1 && forwardError < rebuiltError,
                 std::format("reconstruct_proj through the internal moments up to order 3 as forward solution: {} MEG channels, error {:.3g}", rebuiltByForward ? rebuiltByForward->size() : 0, forwardError));

    // The recording itself: the noisy channel of the sample data
    MatrixXd recording;
    MatrixXd times;
    ok &= expect(raw.read_raw_segment(recording, times), "read the recording");
    //! [bad_channels_maxwell_usage]
    Info unmarked = info;
    unmarked.bads.clear();              // search all MEG channels, as the MNE-Python tutorial
    BadChannelsMaxwellParams badParams; // 40 Hz low-pass, 5 s chunks, z-score limit 7
    badParams.min_count = 1;            // the recording is shorter than five chunks
    const Expected<BadChannelsMaxwell> bads = BadChannelsMaxwell::find(recording, unmarked, badParams);
    //! [bad_channels_maxwell_usage]
    ok &= expect(bads && std::ranges::contains(bads->noisy, std::string("MEG 2443")),
                 bads ? std::format("find_bad_channels_maxwell: noisy {}, flat {}", mne::join(bads->noisy, ", "), mne::join(bads->flat, ", ")) : std::string(bads.error().what()));

    //! [maxwell_movement_comp_usage]
    std::vector<HeadPosition> headPos(1); // one position from t = 0: the head position of the recording
    const Eigen::Matrix4d devHead = info.dev_head_t.trans.cast<double>();
    headPos[0].rotation = Eigen::Quaterniond(Eigen::Matrix3d(devHead.topLeftCorner<3, 3>()));
    headPos[0].translation = devHead.topRightCorner<3, 1>();
    const MatrixXd compensated = MovementCompensation::apply(data, info, headPos, info.sfreq, MovementCompensationParams());

    const TemporaryDirectory dir("ex_dsp_maxwell");
    const std::filesystem::path posPath = dir.file_path("head.pos"); // MaxFilter -headpos format
    const bool posWritten = MovementCompensation::write_head_pos(posPath, headPos).has_value();
    const auto posBack = MovementCompensation::read_head_pos(posPath);
    //! [maxwell_movement_comp_usage]
    double moveError = 0.0;
    for (int k = 0; k < std::ssize(meg); ++k) {
        moveError = std::max(moveError, (compensated.row(meg[k]) - cleaned.row(meg[k])).cwiseAbs().maxCoeff());
    }
    ok &= expect(posWritten && posBack && posBack->size() == 1 && moveError < 1e-5 * megIn.cwiseAbs().maxCoeff(),
                 std::format("MovementCompensation at the recorded head position equals SSS (difference {:.3g}); head positions round-trip", moveError));

    //! [annotate_movement_usage]
    std::vector<HeadPosition> moving(3, headPos[0]); // the head turns 10 degrees about z between 1 s and 1.5 s
    const double firstTime = raw.first_samp / static_cast<double>(info.sfreq);
    for (int k = 0; k < 3; ++k) {
        moving[static_cast<std::size_t>(k)].dTime = firstTime + std::array<double, 3>{0.0, 1.0, 1.5}[static_cast<std::size_t>(k)];
        moving[static_cast<std::size_t>(k)].rotation.normalize(); // a unit quaternion, as in a .pos file
    }
    moving[2].rotation = moving[0].rotation * Eigen::Quaterniond(Eigen::AngleAxisd(10.0 * EIGEN_PI / 180.0, Eigen::Vector3d::UnitZ()));
    AnnotateMovementParams limits;
    limits.rotation_velocity_limit = 5.0; // degrees per s
    const Expected<Annotations> movement = annotate_movement(moving, info.sfreq, raw.first_samp, recording.cols(), devHead, Eigen::MatrixX3d(), limits);
    const Expected<Eigen::Matrix4d> average = compute_average_dev_head_t(moving, info.sfreq, raw.first_samp, recording.cols());
    const HeadPositionTransforms transforms = head_pos_to_trans_rot_t(moving);
    //! [annotate_movement_usage]
    const bool turned = transforms.rotation.size() == 3 && transforms.rotation[2].isApprox(moving[2].rotation.toRotationMatrix(), 1e-12);
    ok &= expect(movement && movement->size() == 1 && (*movement)[0].description == "BAD_mov_rotat_vel" && std::fabs((*movement)[0].onset - 1.0) < 1e-9 &&
                     std::fabs((*movement)[0].duration - 0.5) < 1e-9 && average && average->topRightCorner<3, 1>().isApprox(devHead.topRightCorner<3, 1>()) && turned,
                 "annotate_movement marks the turn of 20 deg/s from 1 s to 1.5 s; average head position and transforms");

    //! [fine_calibration_usage]
    FineCalibration calibration;
    FineCalibrationEntry magnetometer;
    magnetometer.chNumber = 111; // numbers ending in 1 are magnetometers
    magnetometer.position = Vector3d(-0.1066, 0.0464, -0.0604);
    magnetometer.imbalance = VectorXd::Constant(1, 0.996645); // calibration factor
    calibration.push_back(magnetometer);
    const std::filesystem::path calPath = dir.file_path("sss_cal.dat"); // MaxFilter's format
    const bool calWritten = calibration.write(calPath).has_value();
    const auto calBack = FineCalibration::read(calPath);
    //! [fine_calibration_usage]
    ok &= expect(calWritten && calBack && calBack->size() == 1 && calBack->gain_vector()(0) == 0.996645 && calBack->find(111)->position.isApprox(magnetometer.position),
                 "FineCalibration round-trips a magnetometer line");

    //! [filter_chpi_usage]
    const double sFreq = 1000.0;
    mne::Matrix<double> chpi(info.nchan, 4000);
    for (int t = 0; t < 4000; ++t) {
        chpi[meg[0], t] = std::sin(2.0 * kPi * 10.0 * t / sFreq) + std::sin(2.0 * kPi * 83.0 * t / sFreq);
    }
    const std::vector<double> coilFreqs{83.0};
    FilterCHPIParams chpiParams; // +-2 Hz order-4 notches on the MEG channels only
    filter_chpi(chpi, info, sFreq, coilFreqs, chpiParams);
    //! [filter_chpi_usage]
    double at10 = 0.0;
    double at83 = 0.0;
    for (int t = 1000; t < 3000; ++t) {
        at10 += chpi[meg[0], t] * std::sin(2.0 * kPi * 10.0 * t / sFreq);
        at83 += chpi[meg[0], t] * std::sin(2.0 * kPi * 83.0 * t / sFreq);
    }
    ok &= expect(std::fabs(at10 / 1000.0 - 1.0) < 0.05 && std::fabs(at83 / 1000.0) < 0.05,
                 std::format("filter_chpi keeps 10 Hz ({:.3f}) and removes the 83 Hz coil ({:.3f})", at10 / 1000.0, at83 / 1000.0));

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};

    // Two seconds of the recording before and after SSS (MEG 2443 marked bad and reconstructed)
    Info marked = info;
    if (!std::ranges::contains(marked.bads, std::string("MEG 2443"))) {
        marked.bads.push_back("MEG 2443");
    }
    const Expected<MatrixXd> sss = maxwell_filter(marked, recording, MaxwellFilterParams());
    ok &= expect(sss.has_value(), "maxwell_filter of the recording");
    if (!sss) {
        return EXIT_FAILURE;
    }
    const Index samples = std::min<Index>(recording.cols(), static_cast<Index>(2.0 * info.sfreq));
    const std::vector<std::string> shown{"MEG 0113", "MEG 0112", "MEG 0111", "MEG 1331", "MEG 2442", "MEG 2443", "MEG 2441", "MEG 1711"};
    MatrixXd shownRecording(static_cast<Index>(shown.size()), samples);
    MatrixXd shownSss(static_cast<Index>(shown.size()), samples);
    std::vector<viz::TraceBuffer::ChannelSpec> channels;
    for (std::size_t row = 0; row < shown.size(); ++row) {
        const int channel = info.channelIndex(shown[row]);
        shownRecording.row(static_cast<Index>(row)) = recording.row(channel).head(samples);
        shownSss.row(static_cast<Index>(row)) = sss->row(channel).head(samples);
        const RowVectorXd centred = shownSss.row(static_cast<Index>(row)).array() - shownSss.row(static_cast<Index>(row)).mean();
        viz::TraceBuffer::ChannelSpec spec;
        spec.name = shown[row];
        spec.color = viz::Color{20, 90, 180};
        spec.default_scale = static_cast<float>(4.0 * std::sqrt(centred.squaredNorm() / static_cast<double>(samples)));
        spec.bad = shown[row] == "MEG 2443";
        channels.push_back(spec);
    }
    viz::DisplayList traces{1000, 520, viz::Color::white(), {}};
    place(traces, trace_panel("Before SSS", shownRecording, info.sfreq, channels, {}, viz::TraceMarkers{}, 500, 520, metrics, font), 0.0, 0.0);
    place(traces, trace_panel("After SSS", shownSss, info.sfreq, channels, {}, viz::TraceMarkers{}, 500, 520, metrics, font), 500.0, 0.0);
    viz::FigureWriter::save(traces, "sss_before_after",
                            "Two seconds of the sample recording before (left) and after (right) maxwell_filter with the defaults of MNE-Python: the "
                            "slow external interference is removed and the bad MEG 2443 (red) is reconstructed from the multipole expansion.");

    // The noisy z-score of every MEG channel in the first chunk; the noisy ones in red
    if (bads && bads->scores_noisy.cols() > 0) {
        std::vector<double> channelIndex;
        std::vector<double> zScores;
        for (Index k = 0; k < bads->scores_noisy.rows(); ++k) {
            if (!std::isnan(bads->scores_noisy(k, 0))) {
                channelIndex.push_back(static_cast<double>(k));
                zScores.push_back(bads->scores_noisy(k, 0));
            }
        }
        viz::LineChart scores;
        scores.set_title("find_bad_channels_maxwell");
        scores.set_x_label("MEG channel");
        scores.set_y_label("z-score of the SSS residual (first chunk)");
        scores.add_series(channelIndex, zScores, "z-score", viz::Color{20, 90, 180});
        scores.add_series({0.0, static_cast<double>(bads->scores_noisy.rows() - 1)}, {badParams.limit, badParams.limit}, "limit", viz::Color{120, 120, 120}, viz::LineStyle::Dash);
        std::string flaggedLabel = "noisy";
        for (const std::string& name : bads->noisy) {
            const auto megIndex = std::ranges::find(bads->ch_names, name) - bads->ch_names.begin();
            scores.add_series({static_cast<double>(megIndex), static_cast<double>(megIndex)}, {0.0, bads->scores_noisy(megIndex, 0)}, std::exchange(flaggedLabel, std::string()),
                              viz::Color{200, 0, 0});
        }
        viz::FigureWriter::save(scores.render(900, 480, metrics, font), "bad_channel_scores",
                                std::format("The z-score of the peak-to-peak SSS residual of every MEG channel in the first 5 s of the sample recording: {} "
                                            "exceeds the limit of {:g} and is noisy (red), as MNE-Python's find_bad_channels_maxwell finds.",
                                            mne::join(bads->noisy, ", "), badParams.limit));
    }

    std::println("{}", ok ? "All dsp Maxwell checks passed." : "dsp Maxwell checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
