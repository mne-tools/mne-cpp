//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Prepare the EEG and MEG of a recording for the Universal Brain Model
 *
 * Reads the MNE sample data and prepares its EEG and its MEG as the Universal Brain Model of Meta FAIR was trained:
 * notch filters at 50 and 60 Hz and their harmonics, a 0.1-75 Hz band-pass, resampling to 200 Hz, robust scaling of
 * each channel and 8-s windows clipped to +/- 20, in tokens of 0.5 s. Each channel is described in MNI305: the EEG
 * electrodes by their position, the MEG sensors by position, direction and type. The inputs equal those of
 * universal_brain.load_processor (test_dsp_universal_brain_python). No model weights are needed or downloaded.
 * With MNE_CPP_FIGURE_DIR set, the window around the first left tone after 20 s and the channel positions in MNI305
 * on the fsaverage scalp are saved there as figures.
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
#include <mne/ml/ml.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <memory>
#include <print>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using Eigen::Index;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kWindow = 8.0; // s, the window of pretraining

/**
 * Draws a few channels of the first window of @p eeg and @p meg, stacked, with the stimulus at @p onset.
 */
void write_window_figure(const UniversalBrainRecording& eeg, const UniversalBrainRecording& meg, const InferenceTensor& eegX,
                         const InferenceTensor& megX, double start, double onset)
{
    LineChart chart;
    chart.set_title(std::format("Universal Brain Model inputs: the 8-s window from {:.2f} s (16 tokens of 0.5 s per channel)", start));
    chart.set_x_label("time in the window (s)");
    chart.set_y_label("robust-scaled value, channels 8 apart");
    const Index nSamples = eegX.shape(2);
    std::vector<double> time(static_cast<std::size_t>(nSamples));
    for (Index t = 0; t < nSamples; ++t) {
        time[static_cast<std::size_t>(t)] = static_cast<double>(t) / eeg.sfreq;
    }
    const std::array<std::pair<const UniversalBrainRecording*, const InferenceTensor*>, 2> devices{{{&meg, &megX}, {&eeg, &eegX}}};
    const std::array<std::vector<std::string>, 2> names{{{"MEG 1331", "MEG 1332", "MEG 0111", "MEG 2443"}, {"EEG 001", "EEG 025", "EEG 053"}}};
    double offset = 0.0;
    for (std::size_t d = 0; d < devices.size(); ++d) {
        const auto& [recording, x] = devices[d];
        for (const std::string& name : names[d]) {
            const auto it = std::ranges::find(recording->channelNames, name);
            if (it == recording->channelNames.end()) {
                continue;
            }
            const Index c = std::distance(recording->channelNames.begin(), it);
            std::vector<double> values(static_cast<std::size_t>(nSamples));
            for (Index t = 0; t < nSamples; ++t) {
                values[static_cast<std::size_t>(t)] = static_cast<double>(x->data()[c * nSamples + t]) - offset;
            }
            chart.add_series(time, values, name);
            offset += 8.0;
        }
    }
    chart.add_series({onset - start, onset - start}, {8.0, -offset}, "left tone", Color{120, 120, 120}, LineStyle::Dash);
    const FontTextMetrics metrics(FontLibrary::shared());
    FigureWriter::save(chart.render(1000, 620, metrics, Font{"", 0.0, 13.0}),
                       "ubm_window",
                       std::format("One 8-s window of the inputs of the Universal Brain Model from the MNE sample data (from {:.2f} s, "
                                   "the left tone at {:.2f} s dashed): MEG magnetometer and gradiometers, EEG, filtered 0.1-75 Hz "
                                   "with notches at 50 and 60 Hz, at 200 Hz, robust-scaled per channel and clipped at +/- 20; "
                                   "MEG 2443 and EEG 053 are bad channels, which the model reads as well.",
                                   start,
                                   onset));
}

/**
 * Draws the channel positions of @p eeg and @p meg in MNI305 on the scalp of fsaverage, from the front and from the
 * left, and records where they are.
 */
void write_position_figure(const UniversalBrainRecording& eeg, const UniversalBrainRecording& meg, const BEMSurface& scalpSurface)
{
    if (!FigureWriter::enabled()) {
        return;
    }
    // fsaverage's surface RAS is MNI305, so its MRI frame is the frame of the positions
    const Transform mniToFsaverage = Transform::identity(FIFFV_MNE_COORD_MNI_TAL, FIFFV_COORD_MRI);
    const Color eegColor{230, 160, 30};
    const Color megColor{90, 150, 230};
    FigurePlacement placement(FIFFV_COORD_MRI);
    BrainSnapshot snapshot;
    auto scalp = std::make_shared<BrainSurface>();
    scalp->fromBemSurface(scalpSurface, Color{230, 190, 160});
    scalp->setTissueType(BrainSurface::TissueSkin);
    snapshot.set_surface("bem_head", scalp);
    const std::array<std::tuple<const UniversalBrainRecording*, const char*, Color>, 2> devices{
        {{&eeg, "electrode", eegColor}, {&meg, "meg_sensor", megColor}}};
    for (const auto& [recording, role, color] : devices) {
        auto inFsaverage = mniToFsaverage.apply(recording->positions);
        if (!inFsaverage) {
            Log::critical("{}", inFsaverage.error().what());
            return;
        }
        std::vector<Eigen::Vector3f> points;
        for (Index c = 0; c < inFsaverage->size(); ++c) {
            const Position position = inFsaverage->at(c);
            if (position.r().allFinite()) {
                points.push_back(position.r());
                placement.add(role).at(position).with_name(recording->channelNames[static_cast<std::size_t>(c)]);
            }
        }
        snapshot.set_surface(std::string(role == std::string("electrode") ? "sens_eeg_" : "sens_meg_") + role,
                             MeshFactory::createBatchedSpheres(points, role == std::string("electrode") ? 0.004f : 0.003f, color));
    }
    ViewVisibilityProfile& visible = snapshot.view().visibility;
    visible.sensMeg = visible.sensMegMag = visible.sensEeg = true;
    snapshot.view().bemShader = ShaderMode::Holographic;
    Eigen::Vector3f low;
    Eigen::Vector3f high;
    scalp->boundingBox(low, high);
    snapshot.set_camera((low + high) * 0.5f, (high - low).maxCoeff() * 1.2f);

    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const Color text{230, 230, 230};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 440.0;
    constexpr double kLegend = 36.0;
    Canvas canvas(2 * kWidth, kLegend + kHeight, Color::black());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const std::array<std::pair<Color, std::string>, 2> legend{
        {{eegColor, std::format("{} EEG electrodes", eeg.channelNames.size())}, {megColor, std::format("{} MEG sensors", meg.channelNames.size())}}};
    double x = 12.0;
    for (const auto& [color, label] : legend) {
        canvas.set_pen(color);
        canvas.set_brush(Brush::solid(color));
        canvas.draw_ellipse({x + 6.0, kLegend / 2.0}, 6.0, 6.0);
        canvas.set_pen(text);
        canvas.draw_text(Rect{x + 18.0, 0.0, 240.0, kLegend}, Align::Left | Align::VCenter, label);
        x += 40.0 + metrics.advance(font, label);
    }
    const std::array<std::pair<ViewPreset, const char*>, 2> views{{{ViewPreset::Front, "from the front"}, {ViewPreset::Left, "from the left"}}};
    for (std::size_t i = 0; i < views.size(); ++i) {
        snapshot.view().preset = static_cast<int>(views[i].first);
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
        const double left = static_cast<double>(i) * kWidth;
        canvas.draw_image(Rect{left, kLegend, kWidth, kHeight}, image, true);
        canvas.set_pen(text);
        canvas.draw_text(Rect{left, kLegend + kHeight - 28.0, kWidth, 24.0}, Align::HCenter | Align::VCenter, views[i].second);
    }
    placement.save(FigureWriter::save(canvas.take(),
                                      "sensors_mni305",
                                      "The channel positions the Universal Brain Model reads, in MNI305 on the scalp of fsaverage: the EEG "
                                      "electrodes and the MEG sensors of the MNE sample data, moved from device to head coordinates with "
                                      "dev_head_t and from head coordinates to MNI305 with MNE-Python's fsaverage-trans.fif, as in "
                                      "pretraining; from the front and from the left."));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir());
    CommandLineParser parser("Prepare the EEG and MEG of a recording for the Universal Brain Model.");
    parser.add_help_option();
    parser.add_option({{"raw"}, "Raw recording.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"head"}, "The scalp of fsaverage.", "file", appDir + "/../resources/general/hpiAlignment/fsaverage-head.fif"});
    parser.process(argc, argv, "ex_ubm_preprocessing", MNE_CPP_VERSION);

    auto raw = read_raw(path_from_utf8(parser.value("raw")));
    if (!raw) {
        Log::critical("{}", raw.error().what());
        return 1;
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (!raw->read_raw_segment(data, times)) {
        Log::critical("Cannot read the data of {}", parser.value("raw"));
        return 1;
    }
    const double sfreq = static_cast<double>(raw->info.sfreq);

    // The window starts 2 s before the first left tone (event 1) after 20 s, in s from the first sample
    double onset = 22.0;
    if (auto events = Events::find_events(*raw); events) {
        for (Index e = 0; e < events->events.rows(); ++e) {
            const double t = static_cast<double>(events->events(e, 0) - raw->first_samp) / sfreq;
            if (events->events(e, 2) == 1 && t > 20.0) {
                onset = t;
                break;
            }
        }
    }
    const double start = onset - 2.0;

    //! [universal_brain_preprocessor_usage]
    const UniversalBrainPreprocessor eegPreprocessor(UniversalBrainDevice::Eeg);
    const UniversalBrainPreprocessor megPreprocessor(UniversalBrainDevice::Meg);
    auto eeg = eegPreprocessor.prepare(raw->info, data); // head -> MNI305 by fsaverage-trans.fif, as in pretraining
    auto meg = megPreprocessor.prepare(raw->info, data); // device -> head (dev_head_t) -> MNI305
    if (!eeg || !meg) {
        Log::critical("{}", (eeg ? meg.error() : eeg.error()).what());
        return 1;
    }
    auto eegX = eeg->windows({start}, kWindow); // x: (windows, channels, samples)
    auto megX = meg->windows({start}, kWindow);
    const InferenceTensor eegPositions = eeg->channelPositions(1); // channel_positions: (windows, channels, 3)
    const InferenceTensor megPositions = meg->channelPositions(1); // (windows, channels, 8)
    //! [universal_brain_preprocessor_usage]
    if (!eegX || !megX) {
        Log::critical("{}", (eegX ? megX.error() : eegX.error()).what());
        return 1;
    }
    for (const auto& [name, recording, x, positions] :
         {std::tuple{"EEG", &*eeg, &*eegX, &eegPositions}, std::tuple{"MEG", &*meg, &*megX, &megPositions}}) {
        std::println("{}: {} channels, {} samples at {} Hz; x {}x{}x{} ({} tokens of {} samples per channel), channel_positions {}x{}x{}",
                     name,
                     recording->channelNames.size(),
                     recording->data.cols(),
                     recording->sfreq,
                     x->shape(0),
                     x->shape(1),
                     x->shape(2),
                     x->shape(2) / UniversalBrainRecording::tokenSamples,
                     UniversalBrainRecording::tokenSamples,
                     positions->shape(0),
                     positions->shape(1),
                     positions->shape(2));
    }

    //! [robust_scaler_usage]
    // The scaled channels have median 0 and interquartile range 1 over the recording
    RobustScaler check;
    Matrix<double> channels(meg->data.rows(), meg->data.cols());
    std::copy_n(meg->data.data(), channels.size(), channels.data_handle()); // both store one column per sample
    check.fit(channels);
    const auto centers = check.center();
    const auto scales = check.scale();
    std::println("MEG after scaling: |median| <= {:.1e}, interquartile range {:.4f} to {:.4f}",
                 std::abs(*std::ranges::max_element(centers, {}, [](double x) { return std::abs(x); })),
                 *std::ranges::min_element(scales),
                 *std::ranges::max_element(scales));
    //! [robust_scaler_usage]

    // Where the electrodes land in MNI305: the one at the top of the head
    Index top = 0;
    eeg->positions.rr().col(2).maxCoeff(&top);
    const Eigen::RowVector3f vertex = eeg->positions.rr().row(top);
    std::println("Topmost electrode {} at MNI305 ({:.1f}, {:.1f}, {:.1f}) mm",
                 eeg->channelNames[static_cast<std::size_t>(top)],
                 1000.0f * vertex.x(),
                 1000.0f * vertex.y(),
                 1000.0f * vertex.z());

    auto head = BEMSurfaceSet::read(path_from_utf8(parser.value("head")));
    if (!head || head->empty() || (*head)[0].coord_frame != FIFFV_COORD_MRI) {
        Log::critical("No scalp of fsaverage in MRI coordinates in {}", parser.value("head"));
        return 1;
    }
    write_window_figure(*eeg, *meg, *eegX, *megX, start, onset);
    write_position_figure(*eeg, *meg, (*head)[0]);
    return 0;
}
