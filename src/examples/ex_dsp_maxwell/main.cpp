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
 * Uses the 306-channel sensor geometry of the MNE-CPP test data. The field of
 * a dipole inside the head and a uniform field from outside are computed in
 * closed form, so SSS must keep the first and remove the second. Exits
 * non-zero on any mismatch. With MNE_CPP_FIGURE_DIR set, traces before and
 * after SSS and the bad-channel scores are written there as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/sss/bad_channels_maxwell.h>
#include <mne/base/string_utils.h>
#include <mne/dsp/filter/filter_chpi.h>
#include <mne/dsp/sss/fine_calibration.h>
#include <mne/dsp/sss/movement_compensation.h>
#include <mne/dsp/sss/maxwell_filter.h>

#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/raw.h>

#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/viz/figures/ticks.h>
#include <mne/viz/views/trace_buffer.h>
#include <mne/viz/views/trace_geometry.h>
#include <mne/viz/views/trace_markers.h>
#include <mne/viz/views/trace_view.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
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

/** Field component along each MEG coil normal: a magnetic dipole @p moment at @p pos plus a uniform field @p uniform. */
VectorXd coilField(const Info& info, const std::vector<int>& meg, const Vector3d& pos, const Vector3d& moment, const Vector3d& uniform)
{
    VectorXd b(meg.size());
    for (int k = 0; k < std::ssize(meg); ++k) {
        const ChannelInfo& ch = info.chs[meg[k]];
        const Vector3d r = ch.chpos.r0.cast<double>() - pos;
        const double d = r.norm();
        const Vector3d dipole = (3.0 * r * r.dot(moment) / (d * d) - moment) / (d * d * d);
        b(k) = ch.chpos.ez.cast<double>().normalized().dot(dipole + uniform);
    }
    return b;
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
 * per-second bands, with the channel names on the left, a title above and the time in seconds below.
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
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    QCommandLineOption rawOption("raw", "Raw <file>.", "file",
                                 QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif");
    parser.addOption(rawOption);
    parser.process(app);
    const Raw raw = read_raw_fif(parser.value(rawOption).toStdString()).value();
    Info info = raw.info;
    bool ok = info.nchan > 0;

    // Gradiometers measure field differences in T/m; this example models every MEG coil as a point magnetometer.
    for (ChannelInfo& ch : info.chs) {
        if (ch.kind == FIFFV_MEG_CH) {
            ch.unit = FIFF_UNIT_T;
        }
    }

    //! [sss_usage]
    MaxwellFilter::Params params; // internal order 8, external order 3
    params.origin = Vector3d(0.0, 0.0, 0.04);
    const MaxwellFilter::Basis basis = MaxwellFilter::computeBasis(info, params); // geometry only, reusable for every buffer
    //! [sss_usage]
    const std::vector<int>& meg = basis.megChannelIdx;

    // Device-frame fields: a dipole 3 cm above the expansion origin, and a uniform field from far away
    const Vector3d inside = params.origin + Vector3d(0.01, -0.01, 0.03);
    const VectorXd brain = coilField(info, meg, inside, Vector3d(1e-9, 2e-9, 0.0), Vector3d::Zero());
    const VectorXd noise = coilField(info, meg, inside, Vector3d::Zero(), Vector3d(3e-9, -1e-9, 2e-9));
    MatrixXd data = MatrixXd::Zero(info.nchan, 2);
    for (int k = 0; k < std::ssize(meg); ++k) {
        data(meg[k], 0) = brain(k);
        data(meg[k], 1) = noise(k);
    }

    //! [sss_apply]
    const MatrixXd cleaned = MaxwellFilter::apply(data, basis); // MEG rows replaced by their internal-space reconstruction
    //! [sss_apply]
    MatrixXd megIn(meg.size(), 2);
    MatrixXd megOut(meg.size(), 2);
    for (int k = 0; k < std::ssize(meg); ++k) {
        megIn.row(k) = data.row(meg[k]);
        megOut.row(k) = cleaned.row(meg[k]);
    }
    const double keptBrain = (megOut.col(0) - megIn.col(0)).norm() / megIn.col(0).norm();
    const double keptNoise = megOut.col(1).norm() / megIn.col(1).norm();
    ok &= expect(meg.size() == 306 && keptBrain < 0.05 && keptNoise < 1e-3,
                 std::format("SSS keeps the inside dipole (error {:.3g}) and removes the uniform field (residual {:.3g})", keptBrain, keptNoise));

    //! [bad_channels_maxwell_usage]
    MatrixXd broken = data;
    broken.row(meg[40]).array() += 2e-7; // a sensor with a constant offset the multipole model cannot explain
    BadChannelsMaxwellParams badParams;
    badParams.origin = params.origin;
    badParams.dZThreshold = 50.0; // robust z-score of the reconstruction residual
    const BadChannelsMaxwell bads = BadChannelsMaxwell::find(broken, info, badParams);
    //! [bad_channels_maxwell_usage]
    int worst = 0;
    bads.zScores.maxCoeff(&worst);
    ok &= expect(worst == 40 && std::ranges::contains(bads.badIndices, meg[40]) && std::ranges::contains(bads.badChannels, info.ch_names[meg[40]]),
                 std::format("BadChannelsMaxwell::find ranks {} worst (z = {:.0f}), flagged: {}", info.ch_names[meg[worst]], bads.zScores(worst), mne::join(bads.badChannels, ", ")));

    //! [maxwell_movement_comp_usage]
    std::vector<HeadPosition> headPos(1); // one position from t = 0: identity rotation, no translation
    MovementCompensationParams moveParams;
    moveParams.origin = params.origin;
    const MatrixXd compensated = MovementCompensation::apply(data, info, headPos, 1.0, moveParams);

    QTemporaryDir dir;
    const std::filesystem::path posPath = dir.filePath("head.pos").toStdString(); // MaxFilter -headpos format
    const bool posWritten = MovementCompensation::write_head_pos(posPath, headPos).has_value();
    const auto posBack = MovementCompensation::read_head_pos(posPath);
    //! [maxwell_movement_comp_usage]
    double moveError = 0.0;
    for (int k = 0; k < std::ssize(meg); ++k) {
        moveError = std::max(moveError, (compensated.row(meg[k]) - cleaned.row(meg[k])).cwiseAbs().maxCoeff());
    }
    ok &= expect(posWritten && posBack && posBack->size() == 1 && moveError < 1e-3 * megIn.cwiseAbs().maxCoeff(),
                 "MovementCompensation without movement equals SSS; head positions round-trip");

    //! [fine_calibration_usage]
    FineCalibration calibration;
    FineCalibrationEntry magnetometer;
    magnetometer.chNumber = 111; // numbers ending in 1 are magnetometers
    magnetometer.position = Vector3d(-0.1066, 0.0464, -0.0604);
    magnetometer.imbalance = VectorXd::Constant(1, 0.996645); // calibration factor
    calibration.push_back(magnetometer);
    const std::filesystem::path calPath = dir.filePath("sss_cal.dat").toStdString(); // MaxFilter's format
    const bool calWritten = calibration.write(calPath).has_value();
    const auto calBack = FineCalibration::read(calPath);
    //! [fine_calibration_usage]
    ok &= expect(calWritten && calBack && calBack->size() == 1 && calBack->gain_vector()(0) == 0.996645 && calBack->find(111)->position.isApprox(magnetometer.position),
                 "FineCalibration round-trips a magnetometer line");

    //! [filter_chpi_usage]
    const double sFreq = 1000.0;
    MatrixXd chpi = MatrixXd::Zero(info.nchan, 4000);
    for (int t = 0; t < chpi.cols(); ++t) {
        chpi(meg[0], t) = std::sin(2.0 * kPi * 10.0 * t / sFreq) + std::sin(2.0 * kPi * 83.0 * t / sFreq);
    }
    const std::vector<double> coilFreqs{83.0};
    FilterCHPIParams chpiParams; // +-2 Hz order-4 notches on the MEG channels only
    filterChpi(chpi, info, sFreq, coilFreqs, chpiParams);
    //! [filter_chpi_usage]
    double at10 = 0.0;
    double at83 = 0.0;
    for (int t = 1000; t < 3000; ++t) {
        at10 += chpi(meg[0], t) * std::sin(2.0 * kPi * 10.0 * t / sFreq);
        at83 += chpi(meg[0], t) * std::sin(2.0 * kPi * 83.0 * t / sFreq);
    }
    ok &= expect(std::fabs(at10 / 1000.0 - 1.0) < 0.05 && std::fabs(at83 / 1000.0) < 0.05,
                 std::format("filterChpi keeps 10 Hz ({:.3f}) and removes the 83 Hz coil ({:.3f})", at10 / 1000.0, at83 / 1000.0));

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};

    // One second at 1 kHz: a 10 Hz burst of the inside dipole under a slow external field twice as strong
    const int samples = 1000;
    std::vector<int> strongest(meg.size());
    std::iota(strongest.begin(), strongest.end(), 0);
    std::ranges::partial_sort(strongest, strongest.begin() + 8, [&](int a, int b) { return std::fabs(brain(a)) > std::fabs(brain(b)); });
    strongest.resize(8);
    std::ranges::sort(strongest);
    double brainMax = 0.0;
    double noiseMax = 0.0;
    for (const int k : strongest) {
        brainMax = std::max(brainMax, std::fabs(brain(k)));
        noiseMax = std::max(noiseMax, std::fabs(noise(k)));
    }
    MatrixXd dipoleOnly = MatrixXd::Zero(info.nchan, samples);
    MatrixXd recording = MatrixXd::Zero(info.nchan, samples);
    for (int t = 0; t < samples; ++t) {
        const double time = t / 1000.0;
        const double burst = std::sin(2.0 * kPi * 10.0 * time) * std::exp(-std::pow((time - 0.5) / 0.12, 2));
        const double external = 2.0 * brainMax / noiseMax * std::sin(2.0 * kPi * 1.5 * time + 0.4);
        for (int k = 0; k < std::ssize(meg); ++k) {
            dipoleOnly(meg[k], t) = brain(k) * burst;
            recording(meg[k], t) = brain(k) * burst + noise(k) * external;
        }
    }
    const MatrixXd sss = MaxwellFilter::apply(recording, basis);
    MatrixXd shownRecording(8, samples);
    MatrixXd shownSss(8, samples);
    MatrixXd shownDipole(8, samples);
    std::vector<viz::TraceBuffer::ChannelSpec> channels;
    channels.reserve(8);
    for (int row = 0; row < 8; ++row) {
        const int channel = meg[strongest[row]];
        shownRecording.row(row) = recording.row(channel);
        shownSss.row(row) = sss.row(channel);
        shownDipole.row(row) = dipoleOnly.row(channel);
        channels.push_back({.name = info.ch_names[channel], .type_label = {}, .color = viz::Color{20, 90, 180}, .scale_keys = {}, .default_scale = static_cast<float>(shownRecording.row(row).cwiseAbs().maxCoeff())});
    }
    viz::DisplayList traces{1200, 520, viz::Color::white(), {}};
    for (const auto& [panel, title, x] : {std::tuple{&shownRecording, "Before SSS", 0.0}, std::tuple{&shownSss, "After SSS", 400.0}, std::tuple{&shownDipole, "Inside dipole alone (truth)", 800.0}}) {
        place(traces, trace_panel(title, *panel, 1000.0, channels, {}, viz::TraceMarkers{}, 400, 520, metrics, font), x, 0.0);
    }
    viz::FigureWriter::save(traces, "sss_before_after",
                            std::format("The 8 MEG channels with the strongest dipole field: a 10 Hz burst of a dipole inside the head under a slow uniform "
                                        "field from outside (left); SSS removes the outside field (middle) and leaves the dipole's field (right), error {:.2f} %.",
                                        100.0 * (shownSss - shownDipole).norm() / shownDipole.norm()));

    // Robust z-score of the SSS reconstruction residual of every MEG channel; the flagged ones in red
    std::vector<double> channelIndex(meg.size());
    std::iota(channelIndex.begin(), channelIndex.end(), 0.0);
    viz::LineChart scores;
    scores.set_title("BadChannelsMaxwell::find");
    scores.set_x_label("MEG channel");
    scores.set_y_label("robust z-score of the SSS residual");
    scores.add_series(channelIndex, std::vector<double>(bads.zScores.data(), bads.zScores.data() + bads.zScores.size()), "z-score", viz::Color{20, 90, 180});
    scores.add_series({0.0, channelIndex.back()}, {badParams.dZThreshold, badParams.dZThreshold}, "threshold", viz::Color{120, 120, 120}, viz::LineStyle::Dash);
    std::string flaggedLabel = "flagged bad";
    for (const std::string& name : bads.badChannels) {
        const auto megIndex = std::ranges::find_if(meg, [&](int channel) { return info.ch_names[channel] == name; }) - meg.begin();
        scores.add_series({static_cast<double>(megIndex), static_cast<double>(megIndex)}, {0.0, bads.zScores(megIndex)}, std::exchange(flaggedLabel, std::string()), viz::Color{200, 0, 0});
    }
    viz::FigureWriter::save(scores.render(900, 480, metrics, font), "bad_channel_scores",
                            std::format("Robust z-score of the SSS reconstruction residual per MEG channel: the planted offset on {} gives z = {:.0f}; {} exceed "
                                        "the threshold of {:g} and are flagged bad (red).",
                                        info.ch_names[meg[40]], bads.zScores(40), mne::join(bads.badChannels, ", "), badParams.dZThreshold));

    std::println("{}", ok ? "All dsp Maxwell checks passed." : "dsp Maxwell checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
