//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Artifact detection and repair with the dsp library on a recording with planted defects.
 *
 * Eight EEG channels, one EOG and one ECG channel are simulated. EEG 2 is
 * flat, EEG 5 is noisy, EEG 6 and EEG 7 are bridged, blinks leak into the
 * frontal channels, the heart beats every 0.8 s and two stimuli cause 5 ms
 * spikes. Every detector and repair step must find exactly what was planted;
 * the example exits non-zero otherwise. With MNE_CPP_FIGURE_DIR set, the
 * recording with the detected defects and the repaired channel, and the
 * detected muscle burst, are written there as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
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
#include <format>
#include <print>
#include <random>
#include <string>
#include <string_view>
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
constexpr double kSFreq = 250.0;
constexpr int kEeg = 8;
constexpr int kEog = kEeg;
constexpr int kEcg = kEeg + 1;

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================

Info makeInfo()
{
    Info info;
    info.sfreq = kSFreq;
    for (int i = 0; i < kEeg + 2; ++i) {
        ChannelInfo ch;
        ch.scanNo = ch.logNo = i + 1;
        ch.kind = i < kEeg ? FIFFV_EEG_CH : (i == kEog ? FIFFV_EOG_CH : FIFFV_ECG_CH);
        ch.ch_name = i < kEeg ? "EEG" + std::to_string(i) : (i == kEog ? "EOG" : "ECG");
        ch.range = ch.cal = 1.0f;
        ch.unit = FIFF_UNIT_V;
        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }
    info.nchan = static_cast<int>(info.chs.size());
    return info;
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
viz::DisplayList trace_panel(const std::string& title, const std::string& legend, const MatrixXd& data, double sfreq, const std::vector<viz::TraceBuffer::ChannelSpec>& channels,
                             const std::vector<viz::TraceView::Annotation>& spans, const viz::TraceMarkers& markers, double width,
                             double height, const viz::TextMetrics& metrics, const viz::Font& font)
{
    const double line = metrics.height(font);
    double nameWidth = 0.0;
    for (const viz::TraceBuffer::ChannelSpec& channel : channels) {
        nameWidth = std::max(nameWidth, metrics.advance(font, channel.name) + 16.0);
    }
    const double top = 3 * line + 8;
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
    canvas.draw_text(viz::Rect{0, 4, width, 1.5 * line}, viz::Align::Center, title);
    canvas.set_font(font);
    canvas.draw_text(viz::Rect{0, 4 + 1.5 * line, width, line}, viz::Align::Center, legend);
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

int main()
{
    bool ok = true;

    std::seed_seq seed{11}; // fixed on purpose: the checks below need reproducible data
    std::mt19937 gen(seed);
    std::normal_distribution<double> noise(0.0, 1.0);

    Info info = makeInfo();
    const int n = 2500; // 10 s
    MatrixXd data(kEeg + 2, n);
    std::vector<int> blinkOnsets = {300, 1100, 1900};
    for (int t = 0; t < n; ++t) {
        const double alpha = 10e-6 * std::sin(2.0 * kPi * 10.0 * t / kSFreq);
        double blink = 0.0;
        for (int onset : blinkOnsets) {
            blink += 300e-6 * std::exp(-std::pow((t - onset - 25) / 10.0, 2));
        }
        const double beat = 1e-3 * std::exp(-std::pow(std::fmod(t, 200.0) - 100.0, 2) / 2.0); // every 0.8 s
        for (int c = 0; c < kEeg; ++c) {
            data(c, t) = alpha * (1.0 + 0.1 * c) + 8e-6 * noise(gen) + blink * (c < 2 ? 0.4 : 0.05);
        }
        data(kEog, t) = blink + 2e-6 * noise(gen);
        data(kEcg, t) = beat + 2e-6 * noise(gen);
    }
    data.row(2).setConstant(1e-6);                                                                  // flat channel
    data.row(5) += 40e-6 * MatrixXd::NullaryExpr(1, n, [&]() { return noise(gen); });               // noisy channel
    data.row(7) = data.row(6) + 0.1e-6 * MatrixXd::NullaryExpr(1, n, [&]() { return noise(gen); }); // bridged pair

    //! [artifact_detect_usage]
    ECGEventParams ecg;                                                                   // mne find_ecg_events defaults: 5-35 Hz, automatic QRS threshold
    EOGEventParams eog;                                                                   // mne find_eog_events defaults: 1-10 Hz, automatic peak threshold
    const std::vector<int> beats = ArtifactDetector::detectEcg(data, info, kSFreq, ecg);  // R-peak samples on the ECG channel
    const std::vector<int> blinks = ArtifactDetector::detectEog(data, info, kSFreq, eog); // blink peaks on the EOG channel
    //! [artifact_detect_usage]
    ok &= expect(beats.size() == 12 && std::abs(beats[0] - 100) <= 2 && std::abs(beats[1] - beats[0] - 200) <= 2,
                 std::format("ECG: {} beats, first at sample {} (12 beats every 200 samples from 100)", beats.size(), beats.empty() ? -1 : beats[0]));
    ok &= expect(blinks.size() == 3 && std::abs(blinks[1] - (1100 + 25)) <= 15,
                 std::format("EOG: {} blinks, second at sample {} (3 blinks around 325, 1125, 1925)", blinks.size(), blinks.size() > 1 ? blinks[1] : -1));

    mne::Matrix<double> eeg(kEeg, n);
    for (int t = 0; t < n; ++t) {
        for (int c = 0; c < kEeg; ++c) {
            eeg[c, t] = data(c, t);
        }
    }
    //! [bad_channel_detect_usage]
    BadChannelDetector::Params badParams;
    badParams.dFlatThreshold = 1e-9; // EEG in volts
    const std::vector<int> flat = BadChannelDetector::detectFlat(eeg, badParams.dFlatThreshold);
    const std::vector<int> bad = BadChannelDetector::detect(eeg, badParams);
    //! [bad_channel_detect_usage]
    ok &= expect(flat == std::vector<int>({2}) && std::ranges::contains(bad, 2) && std::ranges::contains(bad, 5),
                 std::format("BadChannelDetector: flat {}, bad {} (flat 2, noisy 5)", flat.size() == 1 ? flat[0] : -1, bad.size()));

    //! [find_bad_channels_lof_usage]
    BadChannelsLOFParams lofParams;
    lofParams.iNNeighbors = 4;
    lofParams.picks = {"eeg"};
    const StringList lofBad = find_bad_channels_lof(data, info, lofParams).value_or(StringList()); // the EEG time courses

    MatrixXd features(6, 2); // the generic LOF score on a 2-D point cloud: one far point
    features << 0.0, 0.0, 0.1, 0.0, 0.0, 0.1, 0.1, 0.1, 0.05, 0.05, 3.0, 3.0;
    const VectorXd lofScores = compute_lof_scores(features, 3);
    //! [find_bad_channels_lof_usage]
    // sklearn.neighbors.LocalOutlierFactor(n_neighbors=3): 0.96746 x 4, 1.10819, 44.47793
    VectorXd sklearnLof(6);
    sklearnLof << 0.96745631, 0.96745631, 0.96745631, 0.96745631, 1.10819419, 44.47792863;
    ok &= expect((lofScores - sklearnLof).cwiseAbs().maxCoeff() < 1e-6,
                 std::format("LOF scores = sklearn (far point {:g}); {} EEG channel(s) flagged", lofScores(5), static_cast<int>(lofBad.size())));

    //! [bridged_electrodes_usage]
    BridgedElectrodeParams bridging; // electrical distance below 0.3 flags a pair
    const std::vector<std::pair<int, int>> bridged = compute_bridged_electrodes(data, info, bridging);
    //! [bridged_electrodes_usage]
    ok &= expect(bridged.size() == 1 && bridged[0] == std::make_pair(6, 7),
                 std::format("bridged electrodes: {} pair(s), first {}-{} (6-7)", bridged.size(), bridged.empty() ? -1 : bridged[0].first, bridged.empty() ? -1 : bridged[0].second));

    //! [eog_regression_usage]
    MatrixXd cleaned = data;
    EOGRegression regression;
    regression.fit(cleaned, info); // EOG channels are found by kind
    regression.apply(cleaned, info);
    //! [eog_regression_usage]
    // Deflection around the second blink peak against the channel mean; averaging 21 samples keeps the noise small
    const auto blinkDeflection = [](const RowVectorXd& row) {
        return row.segment(1115, 21).mean() - row.mean();
    };
    const double beforeBlink = blinkDeflection(data.row(0));
    const double afterBlink = blinkDeflection(cleaned.row(0));
    ok &= expect(std::fabs(regression.coefficients()(0, 0) - 0.4) < 0.02 && std::fabs(afterBlink) < 0.1 * std::fabs(beforeBlink),
                 std::format("EOG regression: beta {:g} (0.4), blink on EEG0 {:g} -> {:g} V", regression.coefficients()(0, 0), beforeBlink, afterBlink));

    //! [set_eeg_reference_usage]
    MatrixXd averageRef = data;
    set_eeg_reference(averageRef, info); // average of the EEG channels; EOG/ECG rows untouched
    //! [set_eeg_reference_usage]
    ok &= expect(averageRef.topRows(kEeg).colwise().sum().cwiseAbs().maxCoeff() < 1e-15 && averageRef.row(kEcg) == data.row(kEcg),
                 "average reference: EEG sums to zero, ECG unchanged");

    MatrixXd stim = data;
    constexpr std::array onsets{500, 1500};
    for (const int onset : onsets) {
        stim.block(0, onset, kEeg, 2).array() += 1e-3; // 8 ms stimulus artefact
    }
    //! [fix_stim_artifact_usage]
    const MatrixView<double> samples(stim.data(), stim.rows(), stim.cols());
    mne::Matrix<int> events(onsets.size(), 3); // sample, before and after
    for (std::size_t e = 0; e < onsets.size(); ++e) {
        events[e, 0] = onsets[e];
        events[e, 2] = 1;
    }
    const bool stimFixed = fix_stim_artifact(samples, events, kSFreq, 1, -0.004, 0.008).has_value(); // a line from -4 ms to +8 ms
    //! [fix_stim_artifact_usage]
    // Inside the window the data must be the straight line between the clean samples at 499 and 502
    double stimErr = stimFixed ? 0.0 : 1.0;
    for (int s = 0; s <= 3; ++s) {
        const VectorXd line = data.col(499) + (data.col(502) - data.col(499)) * (s / 3.0);
        stimErr = std::max(stimErr, (stim.col(499 + s) - line).topRows(kEeg).cwiseAbs().maxCoeff());
    }
    ok &= expect(stimErr < 1e-12, std::format("stimulus artefact replaced by linear interpolation (max deviation {:g} V)", stimErr));

    // Besides the flat EEG2, EEG3 loses contact from 1.0 to 1.2 s
    MatrixXd loose = data;
    loose.row(3).segment(250, 50).setConstant(loose(3, 250));
    //! [annotate_amplitude_usage]
    AnnotateAmplitudeParams amplitude;
    amplitude.flat = 1e-12; // consecutive samples within 1 pV of each other
    StringList flatChannels;
    const Annotations flatSpans = annotate_amplitude(loose, info, kSFreq, amplitude, &flatChannels);
    //! [annotate_amplitude_usage]
    ok &= expect(flatSpans.size() == 1 && flatSpans[0].description == "BAD_flat" && std::abs(flatSpans[0].onset - 1.0) < 1e-12 && flatChannels == StringList{"EEG2"},
                 std::format("annotate_amplitude: {} flat span(s), bad {}", flatSpans.size(), mne::join(flatChannels, ", ")));

    // 4 s of 8 EEG channels at 1 kHz: alpha, a few tones and a 125 Hz EMG burst from 1.5 to 2.5 s
    const double emgSFreq = 1000.0;
    MatrixXd emgData(kEeg, 4000);
    for (int s = 0; s < emgData.cols(); ++s) {
        const double t = s / emgSFreq;
        const double emg = std::clamp(std::min(t - 1.5, 2.5 - t) / 0.05, 0.0, 1.0) * std::sin(2.0 * kPi * 125.0 * t);
        for (int c = 0; c < kEeg; ++c) {
            emgData(c, s) = 10e-6 * std::sin(2.0 * kPi * 10.0 * t + 0.3 * c) + 5e-6 * emg;
            const double tones[4] = {47.0, 83.0, 171.0, 263.0};
            for (int k = 0; k < 4; ++k)
                emgData(c, s) += 1e-6 * std::sin(2.0 * kPi * tones[k] * t + 0.9 * c + 0.4 * k);
        }
    }
    //! [annotate_muscle_zscore_usage]
    AnnotateMuscleZscoreParams muscle; // mne defaults: z > 4 in the 110-140 Hz envelope, gaps < 0.1 s filled
    const Annotations emgBad = annotate_muscle_zscore(emgData, info.pick_info(RowVectorXi::LinSpaced(kEeg, 0, kEeg - 1)), emgSFreq, muscle);
    //! [annotate_muscle_zscore_usage]
    // mne.preprocessing.annotate_muscle_zscore on the same data: one BAD_muscle, onset 1.563 s, duration 0.875 s
    ok &= expect(emgBad.size() == 1 && std::fabs(emgBad[0].onset - 1.563) < 1e-9 && std::fabs(emgBad[0].duration - 0.875) < 1e-9,
                 std::format("annotate_muscle_zscore marks {} EMG burst(s), first at {:g} s for {:g} s (mne: 1.563 s, 0.875 s)", emgBad.size(), emgBad.empty() ? -1.0 : emgBad[0].onset, emgBad.empty() ? -1.0 : emgBad[0].duration));

    // An eye tracker's pupil size recorded in place of EEG0: EyeLink writes 0 while the eye is closed, here 2.0-2.1 s
    MatrixXd eye = data;
    eye.row(0).segment(static_cast<Index>(2.0 * kSFreq), static_cast<Index>(0.1 * kSFreq)).setZero();
    //! [find_blinks_usage]
    FindBlinksParams blinkSearch;
    blinkSearch.sources = {"EEG0"}; // the pupil channels when none are named
    blinkSearch.dropout = 0.0;      // EyeLink's dropout value; NaN when none is given
    const Annotations eyeBlinks = find_blinks(eye, info, kSFreq, blinkSearch).value();
    //! [find_blinks_usage]
    ok &= expect(eyeBlinks.size() == 1 && std::fabs(eyeBlinks[0].onset - 2.0) < 1e-9 && std::fabs(eyeBlinks[0].duration - 0.1) < 1e-9 && eyeBlinks[0].ch_names == StringList{"EEG0"},
                 std::format("find_blinks: {} blink(s), the first at {:g} s for {:g} s (2 s, 0.1 s)", eyeBlinks.size(), eyeBlinks.empty() ? -1.0 : eyeBlinks[0].onset, eyeBlinks.empty() ? -1.0 : eyeBlinks[0].duration));

    // EEG recorded in an MRI scanner: every TR of 1 s adds the same gradient artifact, 100 times the EEG
    std::vector<Index> trOnsets;
    MatrixXd scanned = data;
    for (Index onset = 0; onset + static_cast<Index>(kSFreq) <= scanned.cols(); onset += static_cast<Index>(kSFreq)) {
        trOnsets.push_back(onset);
        for (Index s = 0; s < static_cast<Index>(kSFreq); ++s) {
            scanned.col(onset + s).array() += 1e-3 * std::sin(2.0 * kPi * 37.0 * static_cast<double>(s) / kSFreq);
        }
    }
    //! [gradient_remover_usage]
    // Average artifact subtraction: each TR minus the mean of its neighbours (one before, one after)
    const GradientRemover gradients = GradientRemover::create(scanned, trOnsets, GradientTemplateWindow{1, 1}).value();
    const MatrixXd unscanned = gradients.correct();
    //! [gradient_remover_usage]
    // A TR between two others: its template is the artifact plus the mean EEG of its neighbours, so the corrected
    // TR is the detrended EEG up to that mean, far below the artifact
    const double artifactLeft = (unscanned.middleCols(static_cast<Index>(kSFreq), static_cast<Index>(kSFreq)) - *GradientRemover::create(data, trOnsets, GradientTemplateWindow{1, 1}).value().correctedTr(1)).cwiseAbs().maxCoeff();
    ok &= expect(trOnsets.size() >= 3 && artifactLeft < 1e-9, std::format("GradientRemover: {} TRs, the gradient artifact of TR 1 removed to {:.1e} V", trOnsets.size(), artifactLeft));

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};

    // The recording with the loose contact of EEG3, every channel named after what the detectors found
    std::vector<viz::TraceBuffer::ChannelSpec> channels;
    channels.reserve(kEeg + 2);
    for (int c = 0; c < kEeg; ++c) {
        std::string name = "EEG" + std::to_string(c);
        if (std::ranges::contains(flat, c)) {
            name += " flat";
        } else if (std::ranges::contains(bad, c)) {
            name += " bad";
        } else if (!bridged.empty() && (bridged[0].first == c || bridged[0].second == c)) {
            name += " bridged";
        }
        channels.push_back({.name = name, .type_label = {}, .color = viz::Color{170, 55, 10}, .scale_keys = {}, .default_scale = 150e-6f, .bad = std::ranges::contains(bad, c)});
    }
    channels.push_back({.name = "EOG", .type_label = {}, .color = viz::Color{130, 0, 130}, .scale_keys = {}, .default_scale = 300e-6f});
    channels.push_back({.name = "ECG", .type_label = {}, .color = viz::Color{190, 15, 45}, .scale_keys = {}, .default_scale = 1e-3f});
    std::vector<viz::TraceView::Annotation> spans;
    spans.reserve(blinks.size() + flatSpans.size());
    for (const int blink : blinks) {
        spans.push_back({blink - 25, blink + 25, viz::Color{0, 90, 200}, ""});
    }
    for (const Annotation& span : flatSpans) {
        const int first = static_cast<int>(std::lround(span.onset * kSFreq));
        spans.push_back({first, first + static_cast<int>(std::lround(span.duration * kSFreq)), viz::Color{230, 120, 0}, ""});
    }
    std::string badNames;
    for (const int c : bad) {
        badNames += (badNames.empty() ? "EEG" : ", EEG") + std::to_string(c);
    }
    std::vector<viz::TraceMarkers::Event> heartbeats;
    heartbeats.reserve(beats.size());
    for (const int beat : beats) {
        heartbeats.push_back({beat, 1, viz::Color{190, 15, 45}, "R"});
    }
    viz::TraceMarkers markers;
    markers.set_events(std::move(heartbeats));
    viz::DisplayList detected = trace_panel("Planted defects and what the detectors found", "Orange: flat segment on EEG3     Blue: blinks     Red lines: ECG R peaks", loose, kSFreq, channels, spans, markers, 1000, 540, metrics, font);

    // EEG0 before and after the EOG regression, in microvolts
    std::vector<double> seconds(n);
    std::vector<double> recorded(n);
    std::vector<double> repaired(n);
    for (int t = 0; t < n; ++t) {
        seconds[t] = t / kSFreq;
        recorded[t] = data(0, t) * 1e6;
        repaired[t] = cleaned(0, t) * 1e6;
    }
    viz::LineChart repair;
    repair.set_title("EEG0 repaired by EOGRegression");
    repair.set_x_label("time (s)");
    repair.set_y_label("EEG0 (\u00b5V)");
    repair.add_series(seconds, recorded, "recorded", viz::Color{170, 170, 170});
    repair.add_series(seconds, repaired, "after EOG regression", viz::Color{20, 90, 180});
    detected.height = 840;
    place(detected, repair.render(1000, 300, metrics, font), 0.0, 540.0);
    viz::FigureWriter::save(detected, "artifacts_detected",
                            std::format("Simulated EEG with planted defects and what was detected: {} blinks (blue spans), {} R peaks (red lines), bad channels "
                                        "{} (red), the bridged pair EEG{}-EEG{} and the loose contact of EEG3 (BAD_flat); below, EEG0 after EOG "
                                        "regression (beta {:.2f}) without the blinks.",
                                        blinks.size(), beats.size(), badNames, bridged.empty() ? -1 : bridged[0].first,
                                        bridged.empty() ? -1 : bridged[0].second, regression.coefficients()(0, 0)));

    // The muscle burst: planted from 1.5 to 2.5 s (green), detected by annotate_muscle_zscore (red)
    std::vector<viz::TraceBuffer::ChannelSpec> emgChannels;
    emgChannels.reserve(kEeg);
    for (int c = 0; c < kEeg; ++c) {
        emgChannels.push_back({.name = "EEG" + std::to_string(c), .type_label = {}, .color = viz::Color{170, 55, 10}, .scale_keys = {}, .default_scale = 20e-6f});
    }
    std::vector<viz::TraceView::Annotation> muscleSpans = {{1500, 2500, viz::Color{0, 150, 0}, ""}};
    for (const Annotation& span : emgBad) {
        const int first = static_cast<int>(std::lround(span.onset * emgSFreq));
        muscleSpans.push_back({first, first + static_cast<int>(std::lround(span.duration * emgSFreq)), viz::Color{200, 0, 0}, ""});
    }
    viz::FigureWriter::save(trace_panel("125 Hz muscle burst found by annotate_muscle_zscore", "Green: planted interval (1.5–2.5 s)     Red: detected interval", emgData, emgSFreq, emgChannels, muscleSpans, viz::TraceMarkers{}, 1000, 500, metrics, font),
                            "muscle_burst",
                            std::format("Eight EEG channels with a planted 125 Hz muscle burst from 1.5 to 2.5 s (green); annotate_muscle_zscore marks {:g} to {:g} s "
                                        "as BAD_muscle (red).",
                                        emgBad.empty() ? 0.0 : emgBad[0].onset, emgBad.empty() ? 0.0 : emgBad[0].onset + emgBad[0].duration));

    std::println("{}", ok ? "All dsp artifact checks passed." : "dsp artifact checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
