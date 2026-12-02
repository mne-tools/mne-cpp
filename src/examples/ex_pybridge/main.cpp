//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Python bridge: run a script with arguments and progress reporting, and read a matrix NumPy prints.
 *
 * Every step checks its result and the example exits non-zero on a mismatch. Without a @c python3 on PATH the
 * Python steps are reported as skipped.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/matrix_io.h>
#include <mne/pybridge/python_runner.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdlib>
#include <format>
#include <numbers>
#include <algorithm>
#include <optional>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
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

// A matrix a successful run printed, one row per line, or nothing
std::optional<MatrixXd> matrix_from(const PythonRunnerResult& result)
{
    std::istringstream stream(result.std_out);
    MatrixXd matrix;
    if (!result.success || !mne::read_matrix(matrix, stream) || matrix.size() == 0) {
        return std::nullopt;
    }
    return matrix;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    bool ok = true;

    ok &= expect(parse_progress_line("[progress] 42.5% epoch 3") == std::make_pair(42.5f, std::string("epoch 3")),
                 "progress lines are parsed without starting Python");

    //! [python_runner_usage]
    PythonRunner python; // "python3" from PATH; a timeout or venv is set via PythonRunnerConfig
    std::vector<std::string> progress;
    python.set_progress_callback([&](float pct, std::string_view message) { progress.push_back(std::format("{} {}", pct, message)); });
    const PythonRunnerResult run = python.run_code("import sys\nprint('[progress] 50% half')\nprint(sum(map(int, sys.argv[1:])))", {"2", "3"});
    //! [python_runner_usage]
    const std::optional<MatrixXd> fromNumpy = matrix_from(python.run_code("print('1 2'); print('3 4')")); // one line per row
    if (python.is_python_available()) {
        ok &= expect(run.success && run.std_out.ends_with("5") && progress == std::vector<std::string>{"50 half"},
                     "PythonRunner passes arguments and parses [progress] lines");
        ok &= expect(fromNumpy && *fromNumpy == (Matrix2d() << 1, 2, 3, 4).finished(), "PythonRunner output reads as a matrix");

        //! [pybridge_figure]
        // The same damped 3 Hz oscillation computed by Python (printed at full precision, read back as a matrix) and in C++
        constexpr int kSamples = 400;
        const std::optional<MatrixXd> fromPython =
            matrix_from(python.run_code("import math\nprint(' '.join(repr(math.exp(-k / 120) * math.sin(2 * math.pi * 3 * k / 200)) for k in range(400)))"));
        std::vector<double> t(kSamples);
        std::vector<double> inCpp(kSamples);
        std::vector<double> inPython(kSamples);
        double maxDiff = -1.0;
        if (fromPython && fromPython->rows() == 1 && fromPython->cols() == kSamples) {
            maxDiff = 0.0;
            for (int k = 0; k < kSamples; ++k) {
                const auto i = static_cast<std::size_t>(k);
                t[i] = k / 200.0;
                inCpp[i] = std::exp(-k / 120.0) * std::sin(2.0 * std::numbers::pi * 3.0 * k / 200.0);
                inPython[i] = (*fromPython)(0, k);
                maxDiff = std::max(maxDiff, std::fabs(inPython[i] - inCpp[i]));
            }
        }
        ok &= expect(maxDiff >= 0.0 && maxDiff < 1e-12, std::format("{} values computed by Python match C++ (max difference {:g})", kSamples, maxDiff));
        if (maxDiff >= 0.0) {
            const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
            const viz::Font font{"", 0.0, 13.0};
            viz::LineChart chart;
            chart.set_title("exp(-t / 0.6 s) sin(2 pi 3 Hz t), computed twice");
            chart.set_x_label("time (s)");
            chart.set_y_label("value");
            chart.add_series(t, inPython, "Python (PythonRunner::run_code, read_matrix)", viz::Color{70, 130, 180});
            chart.add_series(t, inCpp, "C++ (std::exp, std::sin)", viz::Color{200, 60, 40}, viz::LineStyle::Dash);
            viz::FigureWriter::save(chart.render(900, 460, metrics, font), "python_vs_cpp",
                                    std::format("A damped oscillation computed by a Python process and read back through PythonRunner "
                                                "(blue) lies on the same values computed in C++ (red dashed); max difference {:.1g}.",
                                                maxDiff));
        }
        //! [pybridge_figure]
    } else {
        std::println("  skip  PythonRunner (python3 not found)");
    }

    std::println("{}", ok ? "All pybridge checks passed." : "pybridge checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
