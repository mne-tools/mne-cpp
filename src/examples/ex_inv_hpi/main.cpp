//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Inverse library: continuous head position (HPI) fitting.
 *
 * Fits the four HPI coils in the first 200 ms of the test recording and
 * compares the device-to-head transform with the head position MaxFilter
 * computed for the same recording (Result/ref_hpiFit_pos.txt, quaternion
 * format). Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/hpi/inv_hpi_data_updater.h>
#include <mne/inv/hpi/inv_hpi_fit.h>
#include <mne/inv/hpi/inv_hpi_fit_data.h>
#include <mne/inv/hpi/inv_hpi_model_parameters.h>
#include <mne/inv/hpi/inv_sensor_set.h>
#include <mne/inv/hpi/inv_signal_model.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/math/matrix_io.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/ticks.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <memory>
#include <vector>
#include <cmath>
#include <cstdlib>
#include <format>
#include <print>
#include <string>
#include <string_view>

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

/** A marker of a panel, in millimetres. */
struct Marker
{
    Vector2d at;            /**< Position. */
    viz::Color color;       /**< Colour. */
    double radius = 4.0;    /**< Radius in pixels. */
    bool ring = false;      /**< A ring instead of a disc. */
    std::string label = {}; /**< Text next to the marker, if any. */
};

//=============================================================================================================
/**
 * Draws markers on axes with the same scale in both directions into @p box.
 *
 * @param[in, out] canvas     Canvas.
 * @param[in]      box        Rectangle of the panel.
 * @param[in]      title      Title above the axes.
 * @param[in]      labels     Labels of the horizontal and the vertical axis.
 * @param[in]      center     Point at the centre of the axes.
 * @param[in]      half       Half the extent of the shorter axis.
 * @param[in]      markers    The markers, drawn in order.
 * @param[in]      metrics    Measures the text.
 * @param[in]      font       Font of ticks and labels.
 */
void draw_markers(viz::Canvas& canvas, const viz::Rect& box, const std::string& title, const std::array<std::string, 2>& labels, const Vector2d& center, double half,
                  const std::vector<Marker>& markers, const viz::TextMetrics& metrics, const viz::Font& font)
{
    const double line = metrics.height(font);
    const viz::Rect area{box.x + 3.0 * line, box.y + 2.0 * line, box.width - 3.0 * line - 10.0, box.height - 4.5 * line};
    const double scale = std::min(area.width, area.height) / (2.0 * half);
    const auto toPixel = [&](const Vector2d& p) {
        return viz::Point{area.center().x + (p.x() - center.x()) * scale, area.center().y - (p.y() - center.y()) * scale};
    };
    const viz::Color text{51, 51, 51};
    canvas.save();
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const double halfWidth = 0.5 * area.width / scale;
    const double halfHeight = 0.5 * area.height / scale;
    for (const double v : viz::nice_ticks(center.x() - halfWidth, center.x() + halfWidth, 5)) {
        const double px = toPixel({v, center.y()}).x;
        canvas.set_pen(viz::Pen{{230, 230, 230}, 1.0});
        canvas.draw_line({px, area.top()}, {px, area.bottom()});
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{px - 40.0, area.bottom() + 4.0, 80.0, line}, viz::Align::HCenter | viz::Align::Top, viz::tick_label(v));
    }
    for (const double v : viz::nice_ticks(center.y() - halfHeight, center.y() + halfHeight, 5)) {
        const double py = toPixel({center.x(), v}).y;
        canvas.set_pen(viz::Pen{{230, 230, 230}, 1.0});
        canvas.draw_line({area.left(), py}, {area.right(), py});
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{box.x, py - line, area.left() - box.x - 6.0, 2.0 * line}, viz::Align::Right | viz::Align::VCenter, viz::tick_label(v));
    }
    canvas.draw_text(viz::Rect{area.left(), area.bottom() + line + 6.0, area.width, line}, viz::Align::Center, labels[0]);
    canvas.save();
    canvas.translate(box.x + 2.0, area.center().y);
    canvas.rotate(-90.0);
    canvas.draw_text(viz::Rect{-0.5 * area.height, 0.0, area.height, line}, viz::Align::Center, labels[1]);
    canvas.restore();
    viz::Font titleFont = font;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.draw_text(viz::Rect{area.left(), box.y, area.width, 1.7 * line}, viz::Align::Center, title);
    canvas.set_font(font);

    canvas.save();
    canvas.clip_rect(area);
    for (const Marker& marker : markers) {
        const viz::Point at = toPixel(marker.at);
        canvas.set_pen(viz::Pen{marker.color, 2.0});
        canvas.set_brush(marker.ring ? viz::Brush{} : viz::Brush::solid(marker.color));
        canvas.draw_ellipse(at, marker.radius, marker.radius);
        if (!marker.label.empty()) {
            // Labels point inwards, so they stay inside the axes
            canvas.set_pen(text);
            const bool right = at.x > area.center().x;
            canvas.draw_text(viz::Rect{right ? at.x - marker.radius - 164.0 : at.x + marker.radius + 4.0, at.y - line, 160.0, 2.0 * line},
                             (right ? viz::Align::Right : viz::Align::Left) | viz::Align::VCenter, marker.label);
        }
    }
    canvas.restore();
    canvas.set_pen(viz::Pen{{136, 136, 136}, 1.0});
    canvas.set_brush(viz::Brush{});
    canvas.draw_rect(area);
    canvas.restore();
}

//=============================================================================================================
/**
 * Writes the fitted HPI coil positions next to the digitised ones in head coordinates: all coils over the head
 * shape seen from above, and each coil enlarged, coil 1 also with the single-coil fit from its seed.
 *
 * @param[in] info        Measurement info, for the head shape points.
 * @param[in] digitized   Digitised coil positions in head coordinates, one per row, in metres.
 * @param[in] fit         The fit, coils ordered like @p digitized.
 * @param[in] seed        Seed of the single-coil fit of coil 1, device coordinates.
 * @param[in] single      Result of the single-coil fit of coil 1, device coordinates.
 */
void write_coil_figure(const Info& info, const MatrixXd& digitized, const HpiFitResult& fit, const RowVector3d& seed, const RowVector3d& single)
{
    const auto coils = static_cast<Index>(std::min<std::size_t>(fit.fittedCoils.size(), static_cast<std::size_t>(digitized.rows())));
    if (coils == 0 || fit.hpiFreqs.size() < static_cast<std::size_t>(coils)) {
        return;
    }
    MatrixX3f device(coils, 3);
    for (Index c = 0; c < coils; ++c) {
        const DigPoint& point = fit.fittedCoils[static_cast<std::size_t>(c)];
        device.row(c) << point.r[0], point.r[1], point.r[2];
    }
    const MatrixXd fitted = 1000.0 * fit.devHeadTrans.apply_trans(device).cast<double>();
    const MatrixXd truth = 1000.0 * digitized;
    MatrixX3f singleDevice(2, 3);
    singleDevice << seed.cast<float>(), single.cast<float>();
    const MatrixXd singleHead = 1000.0 * fit.devHeadTrans.apply_trans(singleDevice).cast<double>();

    const viz::Color grey{200, 200, 200};
    const viz::Color black{40, 40, 40};
    const viz::Color blue{30, 100, 200};
    const viz::Color green{40, 160, 70};
    std::vector<Marker> overview;
    overview.reserve(info.dig.size() + static_cast<std::size_t>(2 * coils));
    for (const DigPoint& point : info.dig) {
        if (point.kind == FIFFV_POINT_EXTRA || point.kind == FIFFV_POINT_EEG || point.kind == FIFFV_POINT_CARDINAL) {
            overview.push_back({Vector2d(1000.0 * point.r[0], 1000.0 * point.r[1]), grey, 2.0});
        }
    }
    for (Index c = 0; c < coils; ++c) {
        overview.push_back({truth.block<1, 2>(c, 0).transpose(), black, 7.0, true, std::format("coil {} ({} Hz)", c + 1, fit.hpiFreqs[static_cast<std::size_t>(c)])});
        overview.push_back({fitted.block<1, 2>(c, 0).transpose(), blue, 3.5});
    }

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kOverview = 520.0;
    constexpr double kZoom = 260.0;
    constexpr double kLegend = 32.0;
    viz::Canvas canvas(kOverview + 2.0 * kZoom, kLegend + kOverview, viz::Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const std::array<std::pair<Marker, std::string>, 5> legend{{{{Vector2d::Zero(), black, 6.0, true}, "digitized coil (truth)"},
                                                                {{Vector2d::Zero(), blue, 4.0}, "fitted coil"},
                                                                {{Vector2d::Zero(), green, 6.0, true}, "seed of the single-coil fit"},
                                                                {{Vector2d::Zero(), green, 4.0}, "single-coil fit"},
                                                                {{Vector2d::Zero(), grey, 3.0}, "head shape"}}};
    double x = 14.0;
    for (const auto& [marker, label] : legend) {
        canvas.set_pen(viz::Pen{marker.color, 2.0});
        canvas.set_brush(marker.ring ? viz::Brush{} : viz::Brush::solid(marker.color));
        canvas.draw_ellipse({x + 6.0, kLegend / 2.0}, marker.radius, marker.radius);
        canvas.set_pen(black);
        canvas.draw_text(viz::Rect{x + 16.0, 0.0, 240.0, kLegend}, viz::Align::Left | viz::Align::VCenter, label);
        x += 36.0 + metrics.advance(font, label);
    }

    const Vector2d headCenter = 0.5 * (truth.leftCols<2>().colwise().minCoeff() + truth.leftCols<2>().colwise().maxCoeff()).transpose();
    draw_markers(canvas, viz::Rect{0.0, kLegend, kOverview, kOverview}, "all coils, head seen from above", {"x (mm)", "y (mm)"}, headCenter, 105.0, overview, metrics, font);

    // Each coil enlarged around its digitised position; the distance includes the z direction
    double half = 1.0;
    for (Index c = 0; c < coils; ++c) {
        half = std::max(half, 1.3 * (fitted.row(c) - truth.row(c)).head<2>().norm());
    }
    half = std::max(half, 1.3 * (singleHead.row(0) - truth.row(0)).head<2>().norm());
    for (Index c = 0; c < std::min<Index>(coils, 4); ++c) {
        std::vector<Marker> zoom{{truth.block<1, 2>(c, 0).transpose(), black, 7.0, true}, {fitted.block<1, 2>(c, 0).transpose(), blue, 4.5}};
        if (c == 0) {
            zoom.push_back({singleHead.block<1, 2>(0, 0).transpose(), green, 6.0, true});
            zoom.push_back({singleHead.block<1, 2>(1, 0).transpose(), green, 3.5});
        }
        const double left = kOverview + (c % 2 == 0 ? 0.0 : kZoom);
        const double top = kLegend + (c < 2 ? 0.0 : kZoom);
        draw_markers(canvas, viz::Rect{left, top, kZoom, kZoom},
                     std::format("coil {}: {:.1f} mm off, GoF {:.1f} %", c + 1, (fitted.row(c) - truth.row(c)).norm(), 100.0 * fit.GoF(c)),
                     {"x (mm)", "y (mm)"}, truth.block<1, 2>(c, 0).transpose(), half, zoom, metrics, font);
    }
    viz::FigureWriter::save(canvas.take(), "hpi_coils",
                            std::format("HPI coil positions fitted from 200 ms of data and moved into head coordinates with the fitted "
                                        "dev_head_t (blue) next to the digitised coils (black rings), from above; the enlarged panels give "
                                        "each coil's 3-D distance, {:.1f} mm on average.",
                                        (fitted.topRows(coils) - truth.topRows(coils)).rowwise().norm().mean()));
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
    const QString data = parser.value(dataOption);
    bool ok = true;

    Raw raw = read_raw_fif((data + "/MEG/sample/test_hpiFit_raw.fif").toStdString()).value();
    const std::shared_ptr<Info> info = std::make_shared<Info>(raw.info);
    MatrixXd segment;
    MatrixXd times;
    ok &= raw.read_raw_segment(segment, times, raw.first_samp, raw.first_samp + static_cast<int>(std::ceil(0.2 * info->sfreq)));

    //! [inv_sensor_set_usage]
    InvSensorSetCreator creator; // reads resources/general/coilDefinitions/coil_def.dat
    std::vector<ChannelInfo> megChannels;
    for (const ChannelInfo& ch : info->chs) {
        if (ch.kind == FIFFV_MEG_CH)
            megChannels.push_back(ch);
    }
    const InvSensorSet sensors = creator.updateSensorSet(megChannels, Accuracy::high); // integration points per coil
    //! [inv_sensor_set_usage]
    ok &= expect(sensors.ncoils() == 306 && sensors.np() == 8 && sensors.rmag().rows() == 306 * 8, "InvSensorSetCreator/InvSensorSet: 306 MEG sensors with 8 integration points each");

    //! [inv_hpi_usage]
    InvHpiDataUpdater updater(info); // good MEG channels, their sensors and the digitised coil positions
    updater.prepareDataAndProjectors(segment, MatrixXd::Identity(info->nchan, info->nchan));
    // The coil frequencies are known but not their order; the first fit with bOrderFrequencies finds it.
    const InvHpiModelParameters model(std::vector<int>({154, 158, 161, 166}), info->sfreq, info->linefreq, true);
    InvHpiFit hpi(updater.getSensors());
    HpiFitResult fit;
    hpi.fit(updater.getProjectedData(), updater.getProjectors(), model, updater.getHpiDigitizer(), true, fit);
    //! [inv_hpi_usage]
    // MaxFilter head position at t = 0: translation (-0.814, -11.046, 53.572) mm. One 200 ms window, so allow 1 mm
    // (test_hpiFit_integration holds the mean over the whole recording to 0.3 mm).
    MatrixXd maxfilter;
    mne::read_matrix(maxfilter, (data + "/Result/ref_hpiFit_pos.txt").toStdString());
    const Vector3d translation = fit.devHeadTrans.trans.block<3, 1>(0, 3).cast<double>();
    const Vector3d reference = maxfilter.block<1, 3>(0, 4).transpose();
    ok &= expect(fit.hpiFreqs == std::vector<int>({166, 154, 161, 158}) && fit.GoF.minCoeff() > 0.98 && (translation - reference).norm() < 0.001,
                 std::format("InvHpiDataUpdater/InvHpiModelParameters/InvHpiFit: coils ordered 166/154/161/158 Hz, head position within {:.3f} mm of MaxFilter", 1e3 * (translation - reference).norm()));

    //! [inv_signal_model_usage]
    // Sine and cosine amplitudes of every coil frequency in every channel, least-squares fitted.
    InvSignalModel signalModel;
    const InvHpiModelParameters ordered(fit.hpiFreqs, info->sfreq, info->linefreq, false);
    const MatrixXd amplitudes = signalModel.fitData(ordered, updater.getProjectedData()); // (sin, cos) x 4 coils, then channels
    //! [inv_signal_model_usage]
    ok &= expect(amplitudes.rows() == 8 && amplitudes.cols() == updater.getProjectedData().rows() && amplitudes.allFinite(),
                 "InvSignalModel: sine and cosine amplitudes of the 4 coils for every channel");

    //! [inv_hpi_fit_data_usage]
    // One coil's magnetic-dipole fit, as InvHpiFit runs it per coil: seeded 5 mm off the fitted position.
    const MatrixXd coilsDevice = fit.devHeadTrans.apply_inverse_trans(updater.getHpiDigitizer().cast<float>()).cast<double>();
    InvHpiFitData coilFit;
    coilFit.m_coilPos = coilsDevice.row(0) + RowVector3d(0.005, 0.0, 0.0);
    const int strongest = amplitudes.row(0).squaredNorm() >= amplitudes.row(4).squaredNorm() ? 0 : 4;
    coilFit.m_sensorData = amplitudes.row(strongest).transpose();
    coilFit.m_sensors = updater.getSensors();
    coilFit.m_matProjector = updater.getProjectors();
    coilFit.m_iMaxIterations = 500;
    coilFit.m_fAbortError = 1e-9f;
    coilFit.doDipfitConcurrent();
    //! [inv_hpi_fit_data_usage]
    ok &= expect((coilFit.m_coilPos - coilsDevice.row(0)).norm() < 0.002 && coilFit.m_errorInfo.error < 0.05,
                 std::format("InvHpiFitData: the single-coil fit returns to within {:.2f} mm of the full fit", 1e3 * (coilFit.m_coilPos - coilsDevice.row(0)).norm()));

    write_coil_figure(*info, updater.getHpiDigitizer(), fit, coilsDevice.row(0) + RowVector3d(0.005, 0.0, 0.0), coilFit.m_coilPos);

    std::println("{}", ok ? "All HPI checks passed." : "HPI checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
