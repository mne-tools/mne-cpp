//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Inverse library: equivalent current dipole fitting in a sphere model.
 *
 * The field of a 30 nAm dipole at (30, 20, 70) mm is computed for the 305 good
 * MEG channels of the sample recording, written as an evoked file and fitted
 * back, once sample by sample (InvDipoleFitData, InvGuessData) and once through
 * the full pipeline (InvDipoleFitSettings, InvDipoleFit). The result must match
 * mne.fit_dipole on the same data (sphere at (0, 0, 40) mm, ad-hoc noise).
 * Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/dipole_fit/inv_dipole_fit.h>
#include <mne/inv/dipole_fit/inv_dipole_fit_data.h>
#include <mne/inv/dipole_fit/inv_dipole_fit_settings.h>
#include <mne/inv/dipole_fit/inv_dipole_forward.h>
#include <mne/inv/dipole_fit/inv_ecd.h>
#include <mne/inv/dipole_fit/inv_ecd_set.h>
#include <mne/inv/dipole_fit/inv_guess_data.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/base/string_utils.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>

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

#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <memory>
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

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================
/**
 * Copies @p part into @p figure with its top-left corner at (@p x, @p y), clipped to its own size.
 *
 * @param[in, out] figure   The figure.
 * @param[in]      part     A figure drawn on its own.
 * @param[in]      x        Left edge in the figure.
 * @param[in]      y        Top edge in the figure.
 */
void place(viz::DisplayList& figure, const viz::DisplayList& part, double x, double y)
{
    const viz::Affine2D shift{1.0, 0.0, 0.0, 1.0, x, y};
    const viz::Clip bounds{viz::Rect{0.0, 0.0, part.width, part.height}, shift};
    figure.commands.reserve(figure.commands.size() + part.commands.size());
    for (viz::Command command : part.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        command.clips.push_back(bounds);
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * Fits the dipole every 5 ms to a response that rises and falls over 300 ms, with sensor noise at a quarter of
 * the ad-hoc noise level (about that of an average of 16 trials), and writes the fitted position, moment and goodness of fit over time, together with the
 * true dipole, as a figure.
 *
 * @param[in] fitData      The fitting data; gives the channels and the noise level.
 * @param[in] guesses      The guess grid.
 * @param[in] gain         Field of a unit dipole at @p truePos along x, y and z (projected, not whitened).
 * @param[in] truePos      Position of the true dipole.
 * @param[in] trueMoment   Moment of the true dipole at the peak of the response.
 * @param[in] r0           Centre of the sphere model.
 * @param[in] info         Measurement info of the channels.
 */
void write_dipole_fit_figure(InvDipoleFitData& fitData, InvGuessData& guesses, const MatrixXf& gain, const Vector3f& truePos, const Vector3f& trueMoment,
                             const Vector3f& r0, const Info& info)
{
    // A quarter of the ad-hoc noise of the fitting data: 5e-13 T/m on gradiometers, 20 fT on magnetometers
    VectorXf noiseStd(fitData.nmeg);
    for (int c = 0; c < fitData.nmeg; ++c) {
        const int index = mne::index_of(info.ch_names, fitData.ch_names[static_cast<std::size_t>(c)]);
        const bool gradiometer = index >= 0 && info.chs[static_cast<std::size_t>(index)].unit == FIFF_UNIT_T_M;
        noiseStd(c) = 0.25f * (gradiometer ? 5e-13f : 20e-15f);
    }

    // The response peaks 100 ms after the start; MEG sees only the moment tangential to the sphere
    const auto samples = static_cast<int>(std::lround(0.3 * info.sfreq)) + 1;
    const auto every = static_cast<int>(std::max(1L, std::lround(0.005 * info.sfreq)));
    const Vector3f radial = (truePos - r0).normalized();
    const float tangential = (trueMoment - trueMoment.dot(radial) * radial).norm();
    std::seed_seq seed{7}; // fixed, so the figure is the same in every run
    std::mt19937 generator(seed);
    std::normal_distribution<float> normal(0.0f, 1.0f);
    std::vector<double> times;
    std::array<std::vector<double>, 3> position;
    std::vector<double> moment;
    std::vector<double> trueAmplitude;
    std::vector<double> goodness;
    times.reserve(static_cast<std::size_t>(samples));
    moment.reserve(static_cast<std::size_t>(samples));
    trueAmplitude.reserve(static_cast<std::size_t>(samples));
    goodness.reserve(static_cast<std::size_t>(samples));
    for (std::vector<double>& coordinate : position) {
        coordinate.reserve(static_cast<std::size_t>(samples));
    }
    for (int i = 0; i < samples; i += every) {
        const auto t = static_cast<float>(i / info.sfreq);
        const float amplitude = std::exp(-0.5f * std::pow((t - 0.1f) / 0.025f, 2.0f));
        VectorXf b = gain * (amplitude * trueMoment);
        for (int c = 0; c < b.size(); ++c) {
            b(c) += noiseStd(c) * normal(generator);
        }
        InvEcd dipole;
        if (!InvDipoleFitData::fit_one(&fitData, &guesses, t, b, false, dipole) || !dipole.valid) {
            continue;
        }
        times.push_back(1000.0 * t);
        for (std::size_t k = 0; k < position.size(); ++k) {
            position[k].push_back(1000.0 * dipole.rd(static_cast<Index>(k)));
        }
        moment.push_back(1e9 * dipole.Q.norm());
        trueAmplitude.push_back(1e9 * amplitude * tangential);
        goodness.push_back(100.0 * dipole.good);
    }
    if (times.size() < 2) {
        return;
    }

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kWidth = 900.0;
    constexpr double kHeight = 240.0;
    viz::DisplayList figure{kWidth, 3.0 * kHeight, viz::Color::white(), {}};
    const std::array<viz::Color, 3> colors{viz::Color{200, 60, 40}, viz::Color{40, 150, 70}, viz::Color{30, 100, 200}};
    const std::array<const char*, 3> names{"x", "y", "z"};
    viz::LineChart positionChart;
    for (std::size_t k = 0; k < position.size(); ++k) {
        positionChart.add_series(times, position[k], std::format("fitted {}", names[k]), colors[k]);
        positionChart.add_series({times.front(), times.back()}, std::vector<double>(2, 1000.0 * truePos(static_cast<Index>(k))), std::format("true {}", names[k]), colors[k], viz::LineStyle::Dash);
    }
    positionChart.set_title("dipole position");
    positionChart.set_y_label("mm");
    place(figure, positionChart.render(kWidth, kHeight, metrics, font), 0.0, 0.0);

    viz::LineChart momentChart;
    momentChart.add_series(times, moment, "fitted", colors[2]);
    momentChart.add_series(times, trueAmplitude, "true, tangential part", viz::Color{60, 60, 60}, viz::LineStyle::Dash);
    momentChart.set_title("dipole moment");
    momentChart.set_y_label("nAm");
    place(figure, momentChart.render(kWidth, kHeight, metrics, font), 0.0, kHeight);

    viz::LineChart goodnessChart;
    goodnessChart.add_series(times, goodness, {}, colors[1]);
    goodnessChart.set_title("goodness of fit");
    goodnessChart.set_x_label("time (ms)");
    goodnessChart.set_y_label("%");
    place(figure, goodnessChart.render(kWidth, kHeight, metrics, font), 0.0, 2.0 * kHeight);

    viz::FigureWriter::save(figure, "dipole_fit_over_time",
                            std::format("Dipole fitted every 5 ms ({} fits) to a response peaking at 100 ms with sensor noise: near the peak "
                                        "the fit finds the true position (dashed) and the tangential part of the moment and explains most of the "
                                        "field; before and after it, the noise dominates and the fit wanders.",
                                        times.size()));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    QCommandLineOption dataOption("data", "MNE-CPP test data <dir>.", "dir",
                                  QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data");
    parser.addOption(dataOption);
    parser.process(app);
    const QString sampleAve = parser.value(dataOption) + "/MEG/sample/sample_audvis-ave.fif";
    QTemporaryDir tmp;
    bool ok = tmp.isValid();

    const Vector3f truePos(0.03f, 0.02f, 0.07f);
    const Vector3f trueMoment = (30e-9 * Vector3d(1.0, 0.0, 0.2).normalized()).cast<float>();
    // mne.fit_dipole on the same data: the radial part of the moment is silent in a sphere
    const Vector3d mnePosMm(30.00945623584166, 19.97976658598626, 69.98608396579458);
    const Vector3d mneMomentNAm(14.972583573738602, -9.63296316190587, -8.565797930810295);

    //! [inv_dipole_fit_data_usage]
    // MEG channels and SSP projectors from the sample file, sphere at (0, 0, 40) mm, ad-hoc noise
    // (5e-13 T/m gradiometers, 20 fT magnetometers).
    Vector3f r0(0.0f, 0.0f, 0.04f);
    std::unique_ptr<InvDipoleFitData> fitData(InvDipoleFitData::setup_dipole_fit_data(
        {}, sampleAve.toStdString(), {}, &r0, nullptr, false, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, false, {sampleAve.toStdString()}, true, false));
    MatrixXf gain(fitData->nmeg, 3);
    const bool fieldOk = InvDipoleFitData::compute_dipole_field(*fitData, truePos, false, gain) == 0; // projected, not whitened
    VectorXf field = gain * trueMoment;

    InvGuessData guesses({}, {}, 0.0f, 0.02f, 0.015f, fitData.get(), 0.08f); // 15 mm grid in an 80 mm sphere
    std::unique_ptr<InvDipoleForward> atTruth(InvDipoleFitData::dipole_forward_one(fitData.get(), truePos, nullptr));
    InvEcd dipole;
    VectorXf b = field; // fit_one projects and whitens in place
    const bool fitted = InvDipoleFitData::fit_one(fitData.get(), &guesses, 0.0f, b, false, dipole);
    //! [inv_dipole_fit_data_usage]
    ok &= expect(fieldOk && fitted && fitData->nmeg == 305 && guesses.nguess == 627 && atTruth && atTruth->sing.size() == 3 && dipole.valid && (dipole.rd - truePos).norm() < 1e-3f && (1e9 * dipole.Q.cast<double>() - mneMomentNAm).norm() < 0.02 * mneMomentNAm.norm() && dipole.good > 0.9999f,
                 "InvDipoleFitData/InvGuessData/InvDipoleForward/InvEcd: one sample fits the dipole like mne.fit_dipole");

    // Hand the field to the pipeline as an evoked file with two samples.
    EvokedSet evokedSet = read_evokeds(sampleAve.toStdU16String()).value();
    Evoked evoked = evokedSet.evoked[0].pick_channels(StringList(fitData->ch_names.begin() + 0, fitData->ch_names.begin() + 0 + fitData->nmeg));
    evoked.info.bads.clear();
    evoked.data = field.cast<double>().replicate(1, 2);
    evoked.first = 0;
    evoked.last = 1;
    evoked.times = RowVectorXf::LinSpaced(2, 0.0f, 1.0f / static_cast<float>(evoked.info.sfreq));
    evoked.nave = 1;
    EvokedSet synthetic;
    synthetic.info = evoked.info;
    synthetic.evoked.push_back(evoked);
    ok &= expect(write_evokeds(tmp.filePath("synthetic-ave.fif").toStdU16String(), synthetic).has_value(), "EvokedSet writes the synthetic field");

    //! [inv_dipole_fit_usage]
    InvDipoleFitSettings settings; // the options of the MNE-C mne_dipole_fit tool
    settings.measname = tmp.filePath("synthetic-ave.fif").toStdString();
    settings.include_meg = true;
    settings.include_eeg = false;
    settings.guess_mindist = 0.0f;
    settings.tmin = 0.0f;
    settings.dipname = tmp.filePath("fit.dat").toStdString(); // MNE-C .dat dipole file
    settings.checkIntegrity();
    InvDipoleFit fit(&settings);
    InvEcdSet dipoles = fit.calculateFit();
    const std::filesystem::path dipPath = tmp.filePath("fit.dip").toStdU16String();
    const bool saved = dipoles.save_dipoles_dip(dipPath); // readable by mne.read_dipole
    const InvEcdSet reread = InvEcdSet::read_dipoles_dip(dipPath);
    //! [inv_dipole_fit_usage]
    const Vector3d posMm = dipoles.size() > 0 ? Vector3d(1e3 * dipoles[0].rd.cast<double>()) : Vector3d::Zero();
    ok &= expect(saved && dipoles.size() == 1 && dipoles[0].valid && (posMm - mnePosMm).norm() < 1.0 && std::abs(100.0 * dipoles[0].good - 99.99996959113513) < 0.01 && dipoles[0].nfree == 297 && reread.size() == 1 && (reread[0].rd - dipoles[0].rd).norm() < 1e-4f,
                 "InvDipoleFitSettings/InvDipoleFit/InvEcdSet: the pipeline fit matches mne.fit_dipole and round-trips through .dip");

    // The same fit sample by sample on a response with noise
    write_dipole_fit_figure(*fitData, guesses, gain, truePos, trueMoment, r0, evokedSet.info);

    std::println("{}", ok ? "All dipole fit checks passed." : "dipole fit checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
