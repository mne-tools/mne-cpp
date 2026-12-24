//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Math library on inputs with known answers.
 *
 * Expected values come from NumPy (pseudo-inverse, condition number, FFT
 * frequencies), MNE-Python 1.11 (baseline rescaling) or closed forms (sphere,
 * minimum, clusters, warp of a pure translation). The example exits non-zero
 * if any value disagrees.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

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
#include <initializer_list>
#include <limits>
#include <numeric>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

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

bool expectValues(MatrixView<const double> actual, std::initializer_list<double> expected, double tol, std::string_view what)
{
    if (actual.size() != expected.size()) {
        return expect(false, what);
    }
    double err = 0.0;
    std::size_t k = 0;
    for (double value : expected) {
        const double difference = std::fabs(actual.data_handle()[k++] - value); // column-major, as NumPy ravel(order="F")
        if (!std::isfinite(difference)) {
            return expect(false, what);
        }
        err = std::max(err, difference);
    }
    return expect(err < tol, std::format("{} (max error {:g})", what, err));
}

//=============================================================================================================
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y); the figure grows to hold it. */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    figure.width = std::max(figure.width, x + panel.width);
    figure.height = std::max(figure.height, y + panel.height);
    figure.background = figure.background ? figure.background : panel.background;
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
/** Points drawn as dots, optionally named. */
struct Markers
{
    std::string label;                   /**< Legend entry. */
    viz::Color color;                    /**< Fill colour. */
    std::vector<viz::Point> points;      /**< Positions in data units. */
    double radius = 4.0;                 /**< Dot radius in pixels. */
    std::vector<std::string> names = {}; /**< Text next to each point, none if empty. */
};

//=============================================================================================================
/** A polyline in data units. */
struct Curve
{
    std::string label;                            /**< Legend entry, none if empty. */
    viz::Color color;                             /**< Line colour. */
    std::vector<viz::Point> points;               /**< Vertices in data units. */
    viz::LineStyle style = viz::LineStyle::Solid; /**< Dash pattern. */
};

//=============================================================================================================
/** A scatter plot with equal scales on both axes, ticks, axis labels and a legend row below the axes. */
viz::DisplayList scatter_panel(const std::string& title, const std::string& xLabel, const std::string& yLabel, const std::vector<Curve>& curves,
                               const std::vector<Markers>& markers, double width, double height, const viz::TextMetrics& metrics, const viz::Font& font)
{
    const double line = metrics.height(font);
    const double left = 64.0;
    const double top = 2.0 * line + 12.0;
    const double plotWidth = width - left - 16.0;
    const double plotHeight = height - top - 5.0 * line - 34.0; // two legend rows below
    constexpr double limit = std::numeric_limits<double>::max();
    viz::Point lo{limit, limit}, hi{-limit, -limit};
    const auto includePoints = [&](std::span<const viz::Point> points) {
        for (const auto& p : points) {
            lo.x = std::min(lo.x, p.x);
            lo.y = std::min(lo.y, p.y);
            hi.x = std::max(hi.x, p.x);
            hi.y = std::max(hi.y, p.y);
        }
    };
    for (const Curve& c : curves) {
        includePoints(c.points);
    }
    for (const Markers& m : markers) {
        includePoints(m.points);
    }
    const viz::Point centre = (lo + hi) * 0.5;
    const viz::Point span{std::max(hi.x - lo.x, 1e-12) * 1.15, std::max(hi.y - lo.y, 1e-12) * 1.15};
    const double scale = std::min(plotWidth / span.x, plotHeight / span.y); // pixels per data unit, equal on both axes
    const auto toPixel = [&](viz::Point p) {
        return viz::Point{left + 0.5 * plotWidth + (p.x - centre.x) * scale, top + 0.5 * plotHeight - (p.y - centre.y) * scale};
    };
    const double xMin = centre.x - 0.5 * plotWidth / scale;
    const double xMax = centre.x + 0.5 * plotWidth / scale;
    const double yMin = centre.y - 0.5 * plotHeight / scale;
    const double yMax = centre.y + 0.5 * plotHeight / scale;

    viz::Canvas canvas(width, height, viz::Color::white());
    canvas.set_antialiasing(true);
    viz::Font titleFont = font;
    titleFont.pixel_size *= 1.25;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.draw_text(viz::Rect{0, 4, width, 1.5 * line}, viz::Align::Center, title);
    canvas.set_font(font);
    for (const double t : viz::nice_ticks(xMin, xMax, 8)) {
        const double x = toPixel({t, 0.0}).x;
        canvas.set_pen(viz::Pen{{230, 230, 230}, 1});
        canvas.draw_line({x, top}, {x, top + plotHeight});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{x - 40, top + plotHeight + 4, 80, line}, viz::Align::HCenter | viz::Align::Top, viz::tick_label(t));
    }
    for (const double t : viz::nice_ticks(yMin, yMax, 6)) {
        const double y = toPixel({0.0, t}).y;
        canvas.set_pen(viz::Pen{{230, 230, 230}, 1});
        canvas.draw_line({left, y}, {left + plotWidth, y});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{0, y - line, left - 8, 2 * line}, viz::Align::Right | viz::Align::VCenter, viz::tick_label(t));
    }
    canvas.draw_text(viz::Rect{left, top + plotHeight + line + 6, plotWidth, line}, viz::Align::Center, xLabel);
    canvas.save();
    canvas.translate(14.0, top + 0.5 * plotHeight);
    canvas.rotate(-90.0);
    canvas.draw_text(viz::Rect{-0.5 * plotHeight, -line, plotHeight, 2 * line}, viz::Align::Center, yLabel);
    canvas.restore();

    canvas.save();
    canvas.clip_rect(viz::Rect{left, top, plotWidth, plotHeight});
    for (const Curve& c : curves) {
        std::vector<viz::Point> pixels;
        pixels.reserve(c.points.size());
        for (const auto& p : c.points) {
            pixels.push_back(toPixel(p));
        }
        canvas.set_pen(viz::Pen{c.color, 1.5, c.style});
        canvas.draw_polyline(pixels);
    }
    for (const Markers& m : markers) {
        canvas.set_pen(viz::Pen{viz::Color{255, 255, 255}, 0.8});
        canvas.set_brush(viz::Brush::solid(m.color));
        for (std::size_t i = 0; i < m.points.size(); ++i) {
            const viz::Point p = toPixel(m.points[i]);
            canvas.draw_ellipse(p, m.radius, m.radius);
            if (i < m.names.size()) {
                canvas.set_pen(viz::Color{51, 51, 51});
                canvas.draw_text(viz::Rect{p.x + m.radius + 2, p.y - line, 80, 2 * line}, viz::Align::Left | viz::Align::VCenter, m.names[i]);
                canvas.set_pen(viz::Pen{viz::Color{255, 255, 255}, 0.8});
            }
        }
    }
    canvas.restore();
    canvas.set_brush(viz::Brush{});
    canvas.set_pen(viz::Pen{{136, 136, 136}, 1});
    canvas.draw_rect(viz::Rect{left, top, plotWidth, plotHeight});

    // Legend below the axis label, wrapped onto a second row when it does not fit
    double x = left;
    double y = top + plotHeight + 2.0 * line + 14.0;
    const auto next = [&](double itemWidth) {
        if (x > left && x + itemWidth > width - 8.0) {
            x = left;
            y += line + 6.0;
        }
    };
    for (const Curve& c : curves) {
        if (c.label.empty()) {
            continue;
        }
        next(30 + metrics.advance(font, c.label));
        canvas.set_pen(viz::Pen{c.color, 1.5, c.style});
        canvas.draw_line({x, y + 0.5 * line}, {x + 24, y + 0.5 * line});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{x + 30, y, 400, line}, viz::Align::Left | viz::Align::VCenter, c.label);
        x += 30 + metrics.advance(font, c.label) + 20;
    }
    for (const Markers& m : markers) {
        next(16 + metrics.advance(font, m.label));
        canvas.set_pen(viz::Pen{viz::Color{255, 255, 255}, 0.8});
        canvas.set_brush(viz::Brush::solid(m.color));
        canvas.draw_ellipse({x + 6, y + 0.5 * line}, m.radius, m.radius);
        canvas.set_brush(viz::Brush{});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{x + 16, y, 400, line}, viz::Align::Left | viz::Align::VCenter, m.label);
        x += 16 + metrics.advance(font, m.label) + 20;
    }
    return canvas.take();
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    //! [native_dense]
    // Two bipolar EEG channels from three electrode potentials, in microvolts.
    mne::Matrix<double> montage(2, 3);
    montage[0, 0] = montage[1, 1] = 1.0;
    montage[0, 1] = montage[1, 2] = -1.0;
    mne::Vector<double> potentials(3);
    potentials[0] = 6.0;
    potentials[1] = 2.0;
    potentials[2] = -1.0;
    const auto bipolar = montage * potentials;

    // Independent electrodes with equal noise variance: adjacent differences share one electrode.
    const double variance = 0.25;
    const auto covariance = variance * (montage * montage.T());
    //! [native_dense]
    ok &= expect(bipolar[0] == 4.0 && bipolar[1] == 3.0, "bipolar EEG differences are 4 and 3 microvolts");
    ok &= expectValues(covariance, {0.5, -0.25, -0.25, 0.5}, 1e-12, "shared electrode gives negative noise covariance");

    //! [native_sparse]
    // Accumulate each electrode's contribution to the two channels from its sparse column.
    const mne::SparseMatrix<double> sparseMontage(2, {1.0, -1.0, 1.0, -1.0}, {0, 0, 1, 1}, {0, 1, 3, 4});
    mne::Vector<double> differences(sparseMontage.extent(0));
    const auto starts = sparseMontage.outer_starts();
    for (std::size_t col = 0; col < sparseMontage.extent(1); ++col) {
        for (int k = starts[col]; k < starts[col + 1]; ++k) {
            differences[sparseMontage.inner_indices()[k]] += sparseMontage.values()[k] * potentials[col];
        }
    }
    //! [native_sparse]
    ok &= expect(differences[0] == bipolar[0] && differences[1] == bipolar[1], "sparse and dense montages agree");

    //! [linalg_usage]
    const double tall[]{1, 3, 5, 2, 4, 6};                                   // 3 x 2, columns stored consecutively
    const auto inverse = Linalg::pinv(MatrixView<const double>(tall, 3, 2)); // Moore-Penrose, 2 x 3

    const double square[]{4, 2, 1, 3};
    mne::Vector<double> singular;
    const double condition = Linalg::getConditionNumber(MatrixView<const double>(square, 2, 2), singular); // s_max / s_min
    //! [linalg_usage]
    ok &= expectValues(inverse, {-1.3333333333333324, 1.0833333333333326, -0.3333333333333325, 0.33333333333333265, 0.6666666666666657, -0.41666666666666596}, 1e-12, "pinv = numpy.linalg.pinv");
    ok &= expect(std::fabs(condition - 2.6180339887498945) < 1e-12, std::format("condition number {:g} = numpy.linalg.cond", condition));

    //! [numerics_rescale]
    double data[]{1, 2, 2, 2, 3, 2, 4, 4, 6, 4, 8, 4}; // two channels per time point
    const float times[]{-0.2f, -0.1f, 0.0f, 0.1f, 0.2f, 0.3f};
    MatrixView<double> percent(data, 2, 6);
    ok &= Numerics::rescale(percent, times, {-0.2f, 0.0f}, "percent");
    //! [numerics_rescale]
    ok &= expectValues(percent, {-0.5, 0.0, 0.0, 0.0, 0.5, 0.0, 1.0, 1.0, 2.0, 1.0, 3.0, 1.0}, 1e-12, "percent baseline = mne.baseline.rescale");
    ok &= expect(Numerics::gcd(84, 36) == 12 && Numerics::nchoose2(10) == 45, "gcd(84, 36) = 12, 10 choose 2 = 45");

    //! [multitaper_psd]
    const int nSamples = 200;
    const double sFreq = 100.0;
    mne::Vector<double> signal(nSamples);
    for (int t = 0; t < nSamples; ++t) {
        signal[t] = 2.0 * std::sin(2.0 * kPi * 10.0 * t / sFreq); // 10 Hz, amplitude 2
    }
    const auto [tapers, weights] = Multitaper::generateTapers(nSamples);
    const auto spectra = Multitaper::computeTaperedSpectraRow(signal, tapers, nSamples);
    const auto psd = Multitaper::psdFromTaperedSpectra(spectra, weights, nSamples, sFreq);
    const auto freqs = Multitaper::calculateFFTFreqs(nSamples, sFreq);
    //! [multitaper_psd]
    const auto peak = std::ranges::max_element(psd.view()) - psd.view().begin();
    const double power = std::accumulate(psd.view().begin(), psd.view().end(), 0.0) * (freqs[1] - freqs[0]); // integrated one-sided PSD = signal variance
    ok &= expect(freqs.size() == nSamples / 2 + 1 && std::fabs(freqs[peak] - 10.0) < 1e-12,
                 std::format("PSD peaks at {:g} Hz; {} bins match numpy.fft.rfftfreq", freqs[peak], freqs.size()));
    ok &= expect(std::fabs(power - 2.0) < 0.05, std::format("Parseval: integrated PSD {:g} = variance 2", power));

    //! [sphere_fit]
    // Six points on a sphere of radius 0.09 around (0, 0, 0.04), by coordinate column.
    const float xyz[] = {0.09f, -0.09f, 0, 0, 0, 0,
                         0, 0, 0.09f, -0.09f, 0, 0,
                         0.04f, 0.04f, 0.04f, 0.04f, 0.13f, -0.05f};
    const MatrixView<const float> points(xyz, 6, 3);
    const Sphere sphere = Sphere::fit_sphere(points);
    //! [sphere_fit]
    const auto& center = sphere.center();
    ok &= expect(std::hypot(center[0], center[1], center[2] - 0.04f) < 1e-5f && std::fabs(sphere.radius() - 0.09f) < 1e-5f,
                 std::format("sphere centre (0, 0, 0.04), radius {:g}", sphere.radius()));

    //! [simplex_minimize]
    // Minimise the Rosenbrock function from a 3-vertex simplex around (-1, 1); ftol is relative, so the
    // minimum value is offset to 1 (a minimum of exactly 0 never satisfies a relative tolerance)
    auto rosenbrock = [](std::span<const double> x) {
        return 1.0 + 100.0 * std::pow(x[1] - x[0] * x[0], 2) + std::pow(1.0 - x[0], 2);
    };
    double initial[] = {-1.0, -0.9, -1.0, 1.0, 1.0, 1.1}; // x column, then y
    MatrixView<double> simplex(initial, 3, 2);
    std::array<double, 3> values;
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = rosenbrock(std::array{simplex[i, 0], simplex[i, 1]});
    }
    int evaluations = 0;
    const bool converged = SimplexAlgorithm::simplex_minimize<double>(simplex, values, 1e-12, 0.0, rosenbrock, 5000, evaluations);
    const auto best = std::ranges::min_element(values) - values.begin(); // vertices are not sorted on return
    //! [simplex_minimize]
    ok &= expect(converged && std::hypot(simplex[best, 0] - 1.0, simplex[best, 1] - 1.0) < 1e-3,
                 std::format("Rosenbrock minimum (1, 1) after {} evaluations", evaluations));

    //! [kmeans_calculate]
    const double coordinates[] = {0, 0.1, 0, 5, 5.1, 5, 0, 0, 0.1, 5, 5, 5.1}; // x column, then y
    MatrixView<const double> X(coordinates, 6, 2);
    KMeans kmeans(KMeansDistance::SquaredEuclidean, KMeansStart::Sample, 5); // best of 5 replicates
    mne::Vector<int> idx;
    mne::Matrix<double> centroids, distances;
    mne::Vector<double> sumD;
    const bool clustered = kmeans.calculate(X, 2, idx, centroids, sumD, distances);
    //! [kmeans_calculate]
    if (!clustered) {
        return EXIT_FAILURE;
    }
    const bool grouped = idx[0] == idx[1] && idx[1] == idx[2] && idx[3] == idx[4] && idx[4] == idx[5] && idx[0] != idx[3];
    const double lowCentroid = std::min(centroids[0, 0], centroids[1, 0]);
    ok &= expect(grouped && std::fabs(lowCentroid - 0.1 / 3.0) < 1e-12, "KMeans finds both groups and their means");

    //! [warp_calculate]
    // Landmarks moved by a pure translation: the thin-plate spline must reproduce it exactly
    const float landmarks[] = {0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1}; // x column, then y, then z
    const MatrixView<const float> sourceLm(landmarks, 5, 3);
    const Vec3<float> translation{0.5f, -0.2f, 0.1f};
    mne::Matrix<float> destLm(5, 3);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        for (std::size_t i = 0; i < sourceLm.extent(0); ++i) {
            destLm[i, axis] = sourceLm[i, axis] + translation[axis];
        }
    }
    const float samples[] = {0.3f, 0.9f, 0.4f, 0.1f, 0.5f, 0.2f};
    const MatrixView<const float> vertices(samples, 2, 3);
    Warp warp;
    const mne::Matrix<float> warped = warp.calculate(sourceLm, destLm, vertices);
    //! [warp_calculate]
    float warpErr = 0.0f;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        for (std::size_t i = 0; i < vertices.extent(0); ++i) {
            warpErr = std::max(warpErr, std::abs(warped[i, axis] - (vertices[i, axis] + translation[axis])));
        }
    }
    ok &= expect(warpErr < 1e-4f, std::format("TPS warp reproduces the translation (max error {:g})", warpErr));

    //! [matrix_io_usage]
    // Plain text, one row per line: numpy.loadtxt reads it, and values read back bit-identical
    const std::filesystem::path matrixPath = std::filesystem::temp_directory_path() / "ex_math_matrix.txt";
    const double entries[]{0.1, 0.0, -2.0 / 3.0, 1e-6, 3.25, 42.0}; // column-major
    const MatrixView<const double> matrix(entries, 2, 3);
    mne::Matrix<double> readBack;
    const bool roundTrip = mne::write_matrix(matrix, matrixPath, "example matrix") && mne::read_matrix(readBack, matrixPath);
    //! [matrix_io_usage]
    std::filesystem::remove(matrixPath);
    ok &= expect(roundTrip && readBack.view().extents() == matrix.extents() && std::ranges::equal(entries, std::span(readBack.data_handle(), readBack.size())), "text matrix round trip is bit-identical");

    //! [mat_file_usage]
    // MATLAB Level 5 MAT-file: load('ex_math.mat') in MATLAB or scipy.io.loadmat in Python
    const std::filesystem::path matPath = std::filesystem::temp_directory_path() / "ex_math.mat";
    const double sfreq = 600.0;
    const auto written = mne::write_mat_file(matPath, "ex_math", {{"data", matrix}, {"sfreq", MatrixView<const double>(&sfreq, 1, 1)}});
    //! [mat_file_usage]
    ok &= expect(written.has_value() && std::filesystem::file_size(matPath) == 128 + 104 + 72, "MAT-file holds both variables");
    std::filesystem::remove(matPath);

    //! [math_figures]
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::LineChart spectrum;
    spectrum.set_title("PSD of a 10 Hz sine of amplitude 2 (Hann taper)");
    spectrum.set_x_label("frequency (Hz)");
    spectrum.set_y_label("power spectral density (1/Hz)");
    spectrum.add_series(std::vector<double>(freqs.view().begin(), freqs.view().end()), std::vector<double>(psd.view().begin(), psd.view().end()), "PSD");
    spectrum.add_series({10.0, 10.0}, {0.0, psd[peak]}, "10 Hz (expected peak)", viz::Color{150, 150, 150}, viz::LineStyle::Dash);
    viz::FigureWriter::save(spectrum.render(900, 460, metrics, font), "spectrum",
                            std::format("Multitaper::psdFromTaperedSpectra of a 10 Hz sine: the peak lies at {:g} Hz and the integrated PSD, {:.3f}, "
                                        "equals the variance 2 of the signal.",
                                        freqs[peak], power));

    // Sphere fit, k-means and thin-plate spline warp, each with the answer it must reproduce
    const viz::Color gray{150, 150, 150};
    const viz::Color blue{70, 130, 180};
    const viz::Color red{200, 60, 40};
    const viz::Color orange{221, 132, 82};
    viz::DisplayList fits;
    // Oblique view (azimuth 30 deg), so that no two of the six points project onto each other; the sphere's outline is a circle
    const auto project = [](const Vec3<float>& p) {
        return viz::Point{1000.0 * (0.866 * p[0] + 0.5 * p[1]), 1000.0 * static_cast<double>(p[2])};
    };
    const auto outline = [](viz::Point centre, double radius) {
        std::vector<viz::Point> circle;
        circle.reserve(121);
        for (int i = 0; i <= 120; ++i) {
            const double angle = 2.0 * kPi * i / 120.0;
            circle.push_back(centre + viz::Point{std::cos(angle), std::sin(angle)} * radius);
        }
        return circle;
    };
    Markers measured{"points on the sphere", blue, {}};
    for (std::size_t i = 0; i < points.extent(0); ++i) {
        measured.points.push_back(project({points[i, 0], points[i, 1], points[i, 2]}));
    }
    place(fits,
          scatter_panel("Sphere::fit_sphere", "oblique horizontal (mm)", "z (mm)",
                        {{"fitted sphere", red, outline(project(sphere.center()), 1000.0 * static_cast<double>(sphere.radius()))},
                         {"true sphere (radius 90 mm)", gray, outline(project({0.0f, 0.0f, 0.04f}), 90.0), viz::LineStyle::Dash}},
                        {measured, {"fitted centre", red, {project(sphere.center())}, 3.0}}, 440, 500, metrics, font),
          0.0, 0.0);
    Markers groupA{"cluster 1", blue, {}};
    Markers groupB{"cluster 2", orange, {}};
    for (std::size_t i = 0; i < X.extent(0); ++i) {
        (idx[i] == idx[0] ? groupA : groupB).points.emplace_back(X[i, 0], X[i, 1]);
    }
    Markers means{"centroids", red, {}, 6.0};
    for (std::size_t k = 0; k < centroids.extent(0); ++k) {
        means.points.emplace_back(centroids[k, 0], centroids[k, 1]);
    }
    place(fits, scatter_panel("KMeans, k = 2", "x", "y", {}, {groupA, groupB, means}, 440, 500, metrics, font), 440.0, 0.0);
    Markers sourceMarks{"source landmarks", gray, {}};
    Markers destMarks{"target landmarks", blue, {}};
    for (std::size_t i = 0; i < sourceLm.extent(0); ++i) {
        sourceMarks.points.emplace_back(sourceLm[i, 0], sourceLm[i, 1]);
        destMarks.points.emplace_back(destLm[i, 0], destLm[i, 1]);
    }
    Markers before{"vertices", orange, {}};
    Markers after{"warped vertices", red, {}};
    std::vector<Curve> moves;
    for (std::size_t i = 0; i < vertices.extent(0); ++i) {
        before.points.emplace_back(vertices[i, 0], vertices[i, 1]);
        after.points.emplace_back(warped[i, 0], warped[i, 1]);
        moves.push_back({"", gray, {before.points.back(), after.points.back()}});
    }
    place(fits, scatter_panel("Warp (thin-plate spline), x-y view", "x", "y", moves, {sourceMarks, destMarks, before, after}, 440, 500, metrics, font),
          880.0, 0.0);
    viz::FigureWriter::save(fits, "fits",
                            std::format("Known answers: the sphere fitted to six points matches the true sphere (radius {:.2f} mm); k-means "
                                        "finds both groups and their means; the spline warp moves the vertices by the landmark translation.",
                                        1000.0 * static_cast<double>(sphere.radius())));
    //! [math_figures]

    std::println("{}", ok ? "All math checks passed." : "Math checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
