//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Report: summarise an analysis run, figures included, as a self-contained HTML page.
 *
 * Every step checks its result and the example exits non-zero on a mismatch. The report is written to the
 * temporary directory and removed afterwards.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/viz/figures/svg_renderer.h>
#include <mne/viz/report/report.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <print>
#include <system_error>
#include <string>
#include <string_view>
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

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================

/** A damped 10 Hz oscillation as a line chart, standing in for a rendered evoked response. */
viz::DisplayList evokedFigure()
{
    std::vector<double> t(401);
    std::vector<double> v(401);
    for (std::size_t i = 0; i < t.size(); ++i) {
        t[i] = static_cast<double>(i);
        v[i] = 100.0 * std::exp(-t[i] / 80.0) * std::sin(2.0 * 3.141592653589793 * 10.0 * t[i] / 1000.0);
    }
    viz::LineChart chart;
    chart.set_title("MEG 1332");
    chart.set_x_label("time (ms)");
    chart.set_y_label("amplitude (a.u.)");
    chart.add_series(t, v, "evoked response");
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    return chart.render(900, 460, metrics, viz::Font{"", 0.0, 13.0});
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    bool ok = true;
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "ex_report.html";

    //! [report_usage]
    viz::Report report("Auditory evoked responses, sub-01");
    report.add_key_value("Data", {{"Raw file", "sample_audvis_raw.fif"}, {"Channels", "306 MEG, 60 EEG"}});
    report.add_table("Inverse", {"Parameter", "Value"}, {{"Method", "dSPM"}, {"SNR", "3"}, {"Depth", "0.8"}});
    report.add_text("Notes", "Bad channels MEG 2443 and EEG 053 were excluded.");
    const viz::DisplayList evoked = evokedFigure();
    report.add_image("Evoked response", viz::to_svg(evoked), viz::ReportImageFormat::Svg, "MEG 1332, 0 to 400 ms"); // or add_image_file("...", "plot.png")
    report.add_code("Pipeline", "mne_process_raw --raw sample_audvis_raw.fif --lowpass 40");
    const std::string html = report.to_html();
    report.save(path); // one self-contained page: open it in any browser
    //! [report_usage]

    ok &= expect(report.section_count() == 5 && html.find("<td>dSPM</td>") != std::string::npos,
                 "Report renders key-value, table, text, figure and code sections to HTML");
    ok &= expect(html.find("data:image/svg+xml;base64,") != std::string::npos && html.find("<nav class=\"toc\">") != std::string::npos,
                 "the figure is embedded and a table of contents links the sections");
    std::error_code ec;
    ok &= expect(std::filesystem::file_size(path, ec) == html.size(), "Report saves the page"); // fixed-width timestamp
    std::filesystem::remove(path);

    //! [report_figure]
    // The figure the report embeds as SVG, written as PNG for this page
    viz::FigureWriter::save(evoked, "report_figure",
                            std::format("The figure of the report's Evoked response section: a damped 10 Hz oscillation drawn with "
                                        "viz::LineChart, embedded as a {}-byte SVG in the {}-byte self-contained HTML page.",
                                        viz::to_svg(evoked).size(), html.size()));
    //! [report_figure]

    std::println("{}", ok ? "All report checks passed." : "report checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
