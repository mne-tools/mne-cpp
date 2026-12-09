//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January, 2015
 * @brief    Project the 3D sensor positions of a FIFF file onto a 2D channel layout.
 *
 * With MNE_CPP_FIGURE_DIR set, the written layout is drawn with the channel names and saved there as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <print>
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
// MAIN
//=============================================================================================================

/**
 * Reads the sensor positions of one coil type from a FIFF file, or the electrodes of an .elc file, and writes
 * their 2-D layout.
 *
 * Usage: ex_make_layout [--fileIn <fif|elc>] [--fileOut <lout>] [--coilType <type>] [--mirrorX 0|1] [--mirrorY 0|1]
 */
int main(int argc, char* argv[])
{
    // 3012 = FIFFV_COIL_VV_PLANAR_T1: the coil type, unlike the kind, tells sensor layers apart
    std::map<std::string, std::string, std::less<>> options{
        {"--fileIn", (std::filesystem::path(argv[0]).parent_path() / "../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif").string()},
        {"--fileOut", "makeLayout_default.lout"},
        {"--coilType", "3012"},
        {"--mirrorX", "0"},
        {"--mirrorY", "0"}};
    for (int i = 1; i < argc; ++i) {
        const auto option = options.find(std::string_view(argv[i]));
        if (option == options.end() || i + 1 == argc) {
            std::println(stderr, "Usage: {} [--fileIn <fif|elc>] [--fileOut <lout>] [--coilType <type>] [--mirrorX 0|1] [--mirrorY 0|1]", argv[0]);
            return EXIT_FAILURE;
        }
        option->second = argv[++i];
    }

    const std::filesystem::path input = path_from_utf8(options["--fileIn"]);
    const std::string extension = to_lower(input.extension().string());
    std::vector<Vector3d> positions;
    StringList names;

    if (extension == ".fif") {
        const Raw raw = read_raw_fif(input).value();
        const int coilType = to_int(options["--coilType"]).value_or(3012);
        for (std::size_t i = 0; i < raw.info.ch_names.size(); ++i) {
            const auto& position = raw.info.chs[i].chpos;
            if (position.coil_type == coilType) {
                // z flipped so the projection looks onto the top of the head
                positions.emplace_back(position.r0[0], position.r0[1], -position.r0[2]);
                names.push_back(raw.info.ch_names[i]);
            }
        }
    } else if (extension == ".elc") {
        if (const auto cap = ASAElectrodeReader::read_elc(input)) {
            positions = electrode_positions(*cap);
            names = cap->ch_names;
        }
    } else {
        std::println(stderr, "Input file type not supported: {}", input.string());
        return EXIT_FAILURE;
    }
    std::println("Read {} sensor positions", positions.size());

    const LayoutOptions layoutOptions{.radius = 60.0,
                                      .box_width = 5.0,
                                      .box_height = 4.0,
                                      .mirror_x = options["--mirrorX"] == "1",
                                      .mirror_y = options["--mirrorY"] == "1"};
    const auto corners = LayoutMaker::make_layout(positions, layoutOptions);
    if (!corners || !LayoutMaker::write_lout(path_from_utf8(options["--fileOut"]), *corners, names, layoutOptions)) {
        std::println(stderr, "Could not make the layout");
        return EXIT_FAILURE;
    }
    std::println("Wrote {}", options["--fileOut"]);

    // One dot per box centre; sensors at the same place (e.g. the two gradiometers of a pair) share a dot, labelled
    // with the endings that differ, as "0113/2" for MEG 0113 and MEG 0112, after the prefix all names share
    std::map<std::pair<double, double>, std::vector<std::string>> places;
    for (std::size_t i = 0; i < corners->size(); ++i) {
        places[{(*corners)[i].x() + layoutOptions.box_width / 2.0, (*corners)[i].y() + layoutOptions.box_height / 2.0}].push_back(i < names.size() ? names[i] : std::string());
    }
    const auto commonPrefix = [](const std::vector<std::string>& strings) {
        std::size_t common = strings.empty() ? 0 : strings.front().size();
        for (const std::string& s : strings) {
            common = std::min<std::size_t>(common, std::ranges::mismatch(s, strings.front()).in1 - s.begin());
        }
        return common;
    };
    const std::size_t shared = commonPrefix(names);
    std::vector<viz::SensorLayout::Sensor> sensors;
    std::vector<std::string> labels;
    sensors.reserve(places.size());
    labels.reserve(places.size());
    for (const auto& [position, here] : places) {
        const std::size_t common = commonPrefix(here);
        std::string label = here.front().substr(std::min(shared, common), common - std::min(shared, common));
        for (std::size_t k = 0; k < here.size(); ++k) {
            label += (k == 0 ? "" : "/") + here[k].substr(common);
        }
        labels.push_back(std::move(label));
        viz::SensorLayout::Sensor sensor;
        sensor.position = {position.first, position.second};
        sensors.push_back(std::move(sensor));
    }
    viz::SensorLayout layout;
    layout.set_sensors(std::move(sensors));
    // Where the figure puts the sensors: each channel at its box centre, relative to the centre of the layout
    const viz::Rect extent = layout.bounds();
    viz::FigurePlacement placement;
    for (const auto& [position, here] : places) {
        for (const std::string& name : here) {
            placement.add("sensor").at_channel(name).on_layout(position.first - extent.center().x, position.second - extent.center().y);
        }
    }

    // The dots fitted into the figure below a title, the labels above them in the figure's font size
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 12.0};
    const double width = 960.0;
    const double height = 900.0;
    const viz::Rect bounds = layout.bounds();
    const double scale = std::min((width - 100.0) / bounds.width, (height - 100.0) / bounds.height);
    viz::Canvas canvas(width, height, viz::Color::white());
    canvas.set_antialiasing(true);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.set_font(viz::Font{"", 0.0, 17.0, true});
    canvas.draw_text(viz::Rect{0, 10, width, 40}, viz::Align::Center,
                     std::format("{} sensors at {} positions{}", positions.size(), places.size(),
                                 shared > 0 ? ", labelled without \"" + names.front().substr(0, shared) + "\"" : std::string()));
    canvas.save();
    canvas.translate(width / 2.0, 70.0 + (height - 80.0) / 2.0);
    canvas.scale(scale, scale);
    canvas.translate(-bounds.center().x, -bounds.center().y);
    const viz::Affine2D toFigure = canvas.transform();
    layout.draw(canvas, metrics, font);
    canvas.restore();
    canvas.set_font(font);
    const double line = metrics.height(font);
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const viz::Point dot = toFigure.map(layout.scene_position(i));
        canvas.draw_text(viz::Rect{dot.x - 60, dot.y - 11 - line, 120, line}, viz::Align::HCenter | viz::Align::Bottom, labels[i]);
    }
    placement.save(viz::FigureWriter::save(canvas.take(), "layout",
                                           std::format("The 2-D layout written to {}: the {} sensors of {} projected onto a disk of radius {:g}, one dot per position, "
                                                       "labelled with the channel names there.",
                                                       options["--fileOut"], positions.size(), input.filename().string(), layoutOptions.radius)));
    return EXIT_SUCCESS;
}
