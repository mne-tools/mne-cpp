//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    iEEG in channels (channels/ieeg): group sEEG contacts into a lead, derive a bipolar montage and paint contact values onto a surface.
 *
 * Builds a small implantation in code, so it needs no data. Exits non-zero on any mismatch. With
 * MNE_CPP_FIGURE_DIR set, it writes the lead with its contact values painted onto a sphere standing in for the
 * cortex (rendered on the CPU) and the monopolar and bipolar traces of a signal with a common reference.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <print>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}


//=============================================================================================================
/**
 * Appends the commands of @p panel to @p figure, moved by (x, y).
 *
 * @param[in, out] figure   The figure.
 * @param[in] panel         The panel.
 * @param[in] x             Left edge of the panel in the figure.
 * @param[in] y             Top edge of the panel in the figure.
 */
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
 * Paints the contact values onto a sphere of 2.9 cm radius around the origin, which stands in for the cortex
 * (the lead lies on its left side), and writes the lead and the painted surface from the left, whole and close up.
 *
 * @param[in] implantation   The implantation.
 * @param[in] data           Value of each contact, in the order of the implantation's contacts.
 * @param[in] reach          Reach of each contact in metres.
 */
void writeSurfaceFigure(const IEEGImplantation& implantation, const Eigen::VectorXd& data, double reach)
{
    using namespace mne::viz;
    std::shared_ptr<BrainSurface> cortex = MeshFactory::createSphere(Eigen::Vector3f::Zero(), 0.029f, Color{200, 190, 180}, 5);
    cortex->setTissueType(BrainSurface::TissueBrain);
    const Eigen::MatrixX3f vertices = cortex->vertexPositions();
    const Eigen::SparseMatrix<double> weights = IEEGSurfaceMap::weights(implantation.positions(), vertices, reach, IEEGSurfaceMapMode::Sum, false);
    const Eigen::VectorXd painted = weights * data;
    const double top = std::max(painted.maxCoeff(), data.maxCoeff());
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(painted.size()), 0u);
    for (Eigen::Index v = 0; v < painted.size(); ++v) {
        if (painted(v) > 0.0) {
            const Color c = map_color(Colormap::Hot, 0.25 + 0.75 * painted(v) / top);
            colors[static_cast<std::size_t>(v)] = std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (0xFFu << 24);
        }
    }
    cortex->applySourceEstimateColors(colors);

    ElectrodeObject electrodes;
    electrodes.setImplantation(implantation);
    std::map<std::string, float> contactValues;
    for (std::size_t c = 0; c < implantation.contacts().size(); ++c) {
        contactValues[implantation.contacts()[c].name] = static_cast<float>(data(static_cast<Eigen::Index>(c)));
    }
    electrodes.setContactValues(contactValues, "Hot");

    BrainSnapshot snapshot;
    snapshot.set_surface("lh_pial", cortex);
    snapshot.scene().electrodes = &electrodes;
    snapshot.view().overlayMode = ModeSourceEstimate;
    snapshot.view().preset = static_cast<int>(ViewPreset::Left);
    snapshot.set_background(Color::white());

    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    constexpr double kSize = 450.0;
    constexpr double kTitle = 30.0;
    Canvas canvas(2 * kSize, kTitle + kSize, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const Eigen::Vector3f lead = implantation.positions().colwise().mean().transpose();
    const std::array<std::tuple<Eigen::Vector3f, float, const char*>, 2> views{{{Eigen::Vector3f::Zero(), 0.07f, "the stand-in cortex from the left"},
                                                                                {lead, 0.024f, "close up: contacts and painted values"}}};
    for (std::size_t i = 0; i < views.size(); ++i) {
        snapshot.set_camera(std::get<0>(views[i]), std::get<1>(views[i]));
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kSize), static_cast<int>(kSize), 2.0));
        const double left = static_cast<double>(i) * kSize;
        canvas.draw_image(Rect{left, kTitle, kSize, kSize}, image, true);
        canvas.set_pen(Color{51, 51, 51});
        canvas.draw_text(Rect{left, 0.0, kSize, kTitle}, Align::HCenter | Align::VCenter, std::get<2>(views[i]));
    }
    const auto reached = std::ranges::count_if(painted, [](double v) { return v > 0.0; });
    // Where the figure puts the contacts and the largest painted value; the sphere has no anatomy, so the record keeps
    // the frame of the implantation and is checked by the distances between its points
    FigurePlacement placement(FigurePlacement::Frame::Head);
    Eigen::Index strongest = 0;
    data.maxCoeff(&strongest);
    for (std::size_t c = 0; c < implantation.contacts().size(); ++c) {
        const Eigen::Vector3d position = implantation.positions().row(static_cast<Eigen::Index>(c)).transpose().cast<double>();
        const auto index = static_cast<Eigen::Index>(c);
        placement.add(index == strongest ? "strongest_contact" : "contact").at(position).with_name(implantation.contacts()[c].name).with_value(data(index));
    }
    Eigen::Index brightest = 0;
    painted.maxCoeff(&brightest);
    placement.add("painted_peak").at(vertices.row(brightest).transpose().cast<double>()).with_value(painted(brightest));
    placement.save(FigureWriter::save(canvas.take(), "lead_on_surface",
                                      std::format("Depth lead {} with its {} contacts coloured by value ({:g} to {:g}) and the values painted onto the {} vertices within "
                                                  "{:g} mm (weights summed, up to {:.1f}) of a sphere standing in for the cortex.",
                                                  implantation.leads().front().name, implantation.contacts().size(), data.minCoeff(), data.maxCoeff(), reached,
                                                  1000.0 * reach, painted.maxCoeff())));
}

//=============================================================================================================
/**
 * Writes the monopolar traces of the contacts, sharing a common reference signal, next to their bipolar
 * derivations, in which the common signal cancels.
 *
 * @param[in] implantation   The implantation.
 * @param[in] pairs          The bipolar derivations.
 * @param[in] amplitude      Amplitude of the 6 Hz oscillation of each contact, in the order of the contacts.
 */
void writeBipolarFigure(const IEEGImplantation& implantation, const std::vector<DerivationRule>& pairs, const Eigen::VectorXd& amplitude)
{
    using namespace mne::viz;
    // One second at 500 Hz: each contact's own 6 Hz oscillation plus a common 1.5 Hz reference signal
    constexpr int kSamples = 500;
    constexpr double kRate = 500.0;
    const auto contacts = static_cast<Eigen::Index>(implantation.contacts().size());
    Eigen::MatrixXd monopolar(contacts, kSamples);
    std::vector<double> times;
    times.reserve(kSamples);
    for (int n = 0; n < kSamples; ++n) {
        const double t = n / kRate;
        times.push_back(t);
        for (Eigen::Index c = 0; c < contacts; ++c) {
            monopolar(c, n) = amplitude(c) * std::sin(2.0 * std::numbers::pi * 6.0 * t) + 40.0 * std::sin(2.0 * std::numbers::pi * 1.5 * t);
        }
    }
    StringList names;
    names.reserve(implantation.contacts().size());
    for (const IEEGContact& contact : implantation.contacts()) {
        names.push_back(contact.name);
    }
    const Eigen::MatrixXd bipolar = ChannelDerivation::apply(monopolar, names, pairs).first;

    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const auto chart = [&](const Eigen::MatrixXd& traces, const std::vector<std::string>& names, const std::string& title) {
        LineChart plot;
        plot.set_title(title);
        plot.set_x_label("time (s)");
        plot.set_y_label("value");
        for (Eigen::Index r = 0; r < traces.rows(); ++r) {
            std::vector<double> row(static_cast<std::size_t>(traces.cols()));
            for (Eigen::Index n = 0; n < traces.cols(); ++n) {
                row[static_cast<std::size_t>(n)] = traces(r, n);
            }
            plot.add_series(times, row, names[static_cast<std::size_t>(r)]);
        }
        return plot.render(450, 450, metrics, font);
    };
    // The contacts in the order of the lead
    const std::vector<int>& order = implantation.leads().front().contacts;
    Eigen::MatrixXd ordered(static_cast<Eigen::Index>(order.size()), kSamples);
    std::vector<std::string> contactNames;
    std::vector<std::string> amplitudes;
    contactNames.reserve(order.size());
    amplitudes.reserve(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        ordered.row(static_cast<Eigen::Index>(i)) = monopolar.row(order[i]);
        contactNames.push_back(implantation.contacts()[static_cast<std::size_t>(order[i])].name);
        amplitudes.push_back(std::format("{} {:g}", contactNames.back(), amplitude(order[i])));
    }
    std::vector<std::string> pairNames;
    pairNames.reserve(pairs.size());
    for (const DerivationRule& pair : pairs) {
        pairNames.push_back(pair.outputName);
    }
    DisplayList figure{900.0, 450.0, Color::white(), {}};
    place(figure, chart(ordered, contactNames, "Monopolar, common reference"), 0.0, 0.0);
    place(figure, chart(bipolar, pairNames, "Bipolar montage"), 450.0, 0.0);
    FigureWriter::save(figure, "bipolar_traces",
                       std::format("Left: the contacts with 6 Hz oscillations of amplitude {} on a common 1.5 Hz signal; right: the bipolar derivations "
                                   "{}, in which the common signal cancels.",
                                   mne::join(amplitudes, ", "), mne::join(pairNames, " and ")));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    //! [ieeg_implantation_usage]
    // Contacts of one depth lead, 3.5 mm apart, in metres; the lead comes from the names
    std::vector<IEEGContact> contacts;
    for (int k : {3, 1, 2}) {
        IEEGContact contact;
        contact.name = "LA" + std::to_string(k);
        contact.position = Eigen::Vector3f(-0.03f, 0.0f, 0.0035f * float(k - 1));
        contacts.push_back(contact);
    }
    const IEEGImplantation implantation(contacts, "ACPC");
    const IEEGLead& lead = implantation.leads().front(); // contacts ordered LA1, LA2, LA3
    // read_implantation_bids("sub-01_electrodes.tsv") reads the same from BIDS iEEG
    //! [ieeg_implantation_usage]
    ok &= expect(implantation.leads().size() == 1 && lead.name == "LA" && lead.type == IEEGLeadType::Depth && lead.contacts == std::vector<int>({1, 2, 0}),
                 "IEEGImplantation: one depth lead LA, ordered by contact number");

    //! [ieeg_bipolar_usage]
    const std::vector<DerivationRule> pairs = ChannelDerivation::buildBipolar(implantation); // LA1-LA2, LA2-LA3
    Eigen::MatrixXd data(3, 1);                                                              // contacts x samples, file order
    data << 30.0, 10.0, 15.0;                                                                // LA3, LA1, LA2
    const Eigen::MatrixXd bipolar = ChannelDerivation::apply(data, {"LA3", "LA1", "LA2"}, pairs).first;
    //! [ieeg_bipolar_usage]
    ok &= expect(pairs.size() == 2 && pairs[0].outputName == "LA1-LA2" && bipolar(0, 0) == -5.0 && bipolar(1, 0) == -15.0,
                 "ChannelDerivation: LA1-LA2 = -5, LA2-LA3 = -15");

    //! [ieeg_surface_map_usage]
    // Vertices of a surface in the same frame; each takes the values of contacts within 1 cm.
    // Depth contacts lie inside the brain, so they are not projected onto the surface first.
    Eigen::MatrixX3f vertices(2, 3);
    vertices << -0.03f, 0.0f, 0.0f, -0.03f, 0.0f, 0.02f;
    const Eigen::SparseMatrix<double> weights = IEEGSurfaceMap::weights(implantation.positions(), vertices, 0.01,
                                                                        IEEGSurfaceMapMode::Sum, false);
    const Eigen::MatrixXd vertexData = weights * data; // vertices x samples
    //! [ieeg_surface_map_usage]
    // Vertex 0 is at LA1 (weight 1), LA2 3.5 mm (0.65) and LA3 7 mm (0.3) away; vertex 1 is beyond reach
    ok &= expect(std::fabs(vertexData(0, 0) - (10.0 + 0.65 * 15.0 + 0.3 * 30.0)) < 1e-4 && vertexData(1, 0) == 0.0,
                 std::format("IEEGSurfaceMap: vertex 0 = {:g}, vertex 1 = {:g}", vertexData(0, 0), vertexData(1, 0)));

    if (viz::FigureWriter::enabled()) {
        writeSurfaceFigure(implantation, data.col(0), 0.01);
        writeBipolarFigure(implantation, pairs, data.col(0));
    }

    std::println("{}", ok ? "All iEEG checks passed." : "iEEG checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
