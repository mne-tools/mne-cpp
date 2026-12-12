//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Forward library: coil definitions, BEM and sphere models, field maps and forward solutions.
 *
 * Computes fields of a single dipole and a label-restricted forward solution for
 * the sample recording and compares them with MNE-Python 1.11
 * (make_forward_dipole, _make_surface_mapping, _compute_forwards_meeg).
 * Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>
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
#include <memory>
#include <numbers>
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
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

bool near(double value, double expected, double relTol)
{
    return std::fabs(value - expected) <= relTol * std::fabs(expected);
}

//=============================================================================================================
/**
 * Writes the inner skull of the single-layer BEM, the scalp of the four-layer sphere model, the magnetometers and
 * the dipole in head coordinates, from the front and from the left.
 *
 * @param[in] bemPath    The BEM file, MRI coordinates.
 * @param[in] mriHead    MRI-to-head transform.
 * @param[in] info       Measurement info, for the magnetometers.
 * @param[in] rd         Dipole position, head coordinates.
 * @param[in] q          Dipole orientation.
 * @param[in] r0         Centre of the sphere model.
 * @param[in] scalp      Scalp radius of the sphere model.
 */
void write_model_figure(const std::filesystem::path& bemPath, const mne::Transform& mriHead, const Info& info, const Vector3f& rd, const Vector3f& q,
                        const Vector3f& r0, float scalp)
{
    const BEMSurfaceSet bem(bemPath);
    if (bem.size() == 0) {
        return;
    }
    // Where the figure puts the models, sensors and dipole, in head coordinates: every 50th vertex of the inner skull as drawn
    viz::FigurePlacement placement(FIFFV_COORD_HEAD);
    placement.add("dipole").at(Position(rd, FIFFV_COORD_HEAD));
    for (Index v = 0; v < bem[0].rr.rows(); v += 50) {
        placement.add("inner_skull").at(Position(mriHead.trans.topLeftCorner<3, 3>() * bem[0].rr.row(v).transpose() + mriHead.trans.topRightCorner<3, 1>(), mriHead.to));
    }
    viz::BrainSnapshot snapshot;
    auto skull = std::make_shared<viz::BrainSurface>();
    skull->fromBemSurface(bem[0], viz::Color{230, 150, 90, 255});
    skull->transform(mriHead.trans);
    skull->setTissueType(viz::BrainSurface::TissueInnerSkull);
    snapshot.set_surface("bem_inner_skull", skull);
    auto sphere = viz::MeshFactory::createSphere(r0, scalp, viz::Color{120, 170, 230, 255}, 4);
    sphere->setTissueType(viz::BrainSurface::TissueSkin);
    snapshot.set_surface("bem_head", sphere);
    int magnetometers = 0;
    for (const ChannelInfo& ch : info.chs) {
        if (ch.kind == FIFFV_MEG_CH && ch.unit == FIFF_UNIT_T) {
            Eigen::Matrix4f coil = Eigen::Matrix4f::Identity();
            coil.block<3, 1>(0, 0) = ch.chpos.ex;
            coil.block<3, 1>(0, 1) = ch.chpos.ey;
            coil.block<3, 1>(0, 2) = ch.chpos.ez;
            coil.block<3, 1>(0, 3) = ch.chpos.r0;
            const Eigen::Matrix4f head = info.dev_head_t.trans * coil;
            snapshot.set_surface(std::format("sens_meg_mag_{}", ch.ch_name), viz::MeshFactory::createPlate(head.block<3, 1>(0, 3), head, viz::Color{90, 110, 140}, 0.014f));
            placement.add("magnetometer").at(Position(head.block<3, 1>(0, 3), info.dev_head_t.to)).at_channel(ch.ch_name);
            ++magnetometers;
        }
    }
    const viz::Color red{230, 50, 40};
    snapshot.set_surface("dig_static_dipole", viz::MeshFactory::createSphere(rd, 0.005f, red, 3));
    snapshot.set_surface("dig_static_moment", viz::MeshFactory::createCylinder(rd, rd + 0.03f * q, 0.0018f, red));
    snapshot.view().visibility.lh = snapshot.view().visibility.rh = false;
    snapshot.view().visibility.sensMeg = snapshot.view().visibility.sensMegMag = true;
    snapshot.view().bemShader = viz::ShaderMode::Holographic;
    snapshot.set_camera(r0, 0.3f);

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kView = 460.0;
    constexpr double kHeight = 440.0;
    constexpr double kLegend = 34.0;
    viz::Canvas canvas(2.0 * kView, kLegend + kHeight, viz::Color::black());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const viz::Color text{230, 230, 230};
    const std::array<std::pair<viz::Color, std::string>, 4> legend{{{{230, 150, 90, 255}, std::format("BEM inner skull ({} triangles)", bem[0].ntri)},
                                                                    {{120, 170, 230, 255}, std::format("sphere model scalp, {:.0f} mm", 1000.0f * scalp)},
                                                                    {{90, 110, 140, 255}, std::format("{} magnetometers", magnetometers)},
                                                                    {red, "dipole"}}};
    double x = 12.0;
    for (const auto& [color, label] : legend) {
        canvas.set_pen(color);
        canvas.set_brush(viz::Brush::solid(color));
        canvas.draw_ellipse({x + 6.0, kLegend / 2.0}, 6.0, 6.0);
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{x + 18.0, 0.0, 300.0, kLegend}, viz::Align::Left | viz::Align::VCenter, label);
        x += 40.0 + metrics.advance(font, label);
    }
    const std::array<std::pair<viz::ViewPreset, const char*>, 2> views{{{viz::ViewPreset::Front, "from the front"}, {viz::ViewPreset::Left, "from the left"}}};
    for (std::size_t v = 0; v < views.size(); ++v) {
        snapshot.view().preset = static_cast<int>(views[v].first);
        const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kHeight), 2.0));
        canvas.draw_image(viz::Rect{static_cast<double>(v) * kView, kLegend, kView, kHeight}, image, true);
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{static_cast<double>(v) * kView, kLegend + kHeight - 30.0, kView, 24.0}, viz::Align::Center, views[v].second);
    }
    placement.save(viz::FigureWriter::save(canvas.take(), "models",
                                           "The two head models of the example in head coordinates: the inner skull of the single-layer BEM and the scalp "
                                           "of the four-layer sphere model, with the magnetometers and the dipole whose field both compute."));
}

//=============================================================================================================
/**
 * Writes the magnetometer field of a 10 nAm dipole in the sphere model and in the BEM, on one colour scale, and
 * their difference as topographic maps.
 *
 * @param[in] info     Measurement info with the digitizer points.
 * @param[in] meg      The MEG channels, in the order of the fields.
 * @param[in] sphere   Field per A m of the sphere model, one value per channel.
 * @param[in] bem      Field per A m of the BEM.
 * @param[in] rd       Dipole position, head coordinates.
 */
void write_field_figure(const Info& info, const std::vector<ChannelInfo>& meg, const VectorXf& sphere, const VectorXf& bem, const Vector3f& rd)
{
    float radius = 0.0f;
    const Vector3f originHead = viz::SensorFieldMapper::fitSphereOrigin(info, &radius);
    float origin[3] = {originHead.x(), originHead.y(), originHead.z()};
    mne::Transform::apply_trans(origin, info.dev_head_t.inverted(), true);
    const Vector3d center(origin[0], origin[1], origin[2]);

    std::vector<viz::SensorLayout::Sensor> sensors;
    std::array<std::vector<double>, 3> values;
    sensors.reserve(meg.size());
    for (std::vector<double>& v : values) {
        v.reserve(meg.size());
    }
    for (std::size_t c = 0; c < meg.size() && static_cast<Index>(c) < sphere.size() && static_cast<Index>(c) < bem.size(); ++c) {
        if (meg[c].unit != FIFF_UNIT_T) {
            continue;
        }
        sensors.push_back({meg[c].ch_name, viz::topomap_position(meg[c].chpos.r0.cast<double>() - center, {center.x(), center.y()})});
        const double s = 1e7 * sphere(static_cast<Index>(c)); // T per A m -> fT for 10 nAm
        const double b = 1e7 * bem(static_cast<Index>(c));
        values[0].push_back(s);
        values[1].push_back(b);
        values[2].push_back(b - s);
    }
    if (sensors.empty()) {
        return;
    }
    // Where the figure puts the sensors and the extrema of the BEM field, next to the dipole, in head coordinates
    viz::FigurePlacement placement(FIFFV_COORD_HEAD);
    placement.add("dipole").at(Position(rd, FIFFV_COORD_HEAD));
    for (std::size_t i = 0; i < sensors.size(); ++i) {
        placement.add("magnetometer").at_channel(sensors[i].name).on_layout(sensors[i].position.x - center.x(), sensors[i].position.y - center.y()).with_value(values[1][i]);
    }
    const auto [smallest, largest] = std::ranges::minmax_element(values[1]);
    placement.add("field_max").at_channel(sensors[static_cast<std::size_t>(largest - values[1].begin())].name).with_value(*largest);
    placement.add("field_min").at_channel(sensors[static_cast<std::size_t>(smallest - values[1].begin())].name).with_value(*smallest);
    double range = 0.0;
    double difference = 0.0;
    double norm = 0.0;
    for (std::size_t i = 0; i < sensors.size(); ++i) {
        range = std::max({range, std::abs(values[0][i]), std::abs(values[1][i])});
        difference += values[2][i] * values[2][i];
        norm += values[1][i] * values[1][i];
    }

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kMap = 360.0;
    constexpr double kHeight = 380.0;
    viz::Canvas canvas(3.0 * kMap, kHeight, viz::Color::white());
    const std::array<const char*, 3> titles{"sphere model", "single-layer BEM", "BEM minus sphere"};
    for (std::size_t p = 0; p < values.size(); ++p) {
        viz::TopoMapFigure map;
        viz::TopoInterpolatorOptions options;
        options.extrapolation = viz::TopoExtrapolation::Local;
        map.set_options(options);
        map.set_sensors(sensors);
        map.set_head({center.x(), center.y()}, radius);
        map.set_values(values[p]);
        map.set_color_range(-range, range);
        map.set_colormap("red_blue");
        map.set_colorbar_label("fT");
        map.set_title(titles[p]);
        map.resize(kMap, kHeight);
        canvas.save();
        canvas.translate(static_cast<double>(p) * kMap, 0.0);
        map.draw(canvas, metrics, font);
        canvas.restore();
    }
    const std::filesystem::path figure = viz::FigureWriter::save(canvas.take(), "field_maps",
                                                                 std::format("Field of the 10 nAm dipole on the {} magnetometers in the sphere model and in the single-layer BEM, "
                                                                             "on one colour scale: both show the same dipolar pattern, but the sphere model sees only the tangential "
                                                                             "part of this largely radial dipole, so its field is weaker; the difference is {:.0f} % of the BEM field (RMS).",
                                                                             sensors.size(), 100.0 * std::sqrt(difference / norm)));
    placement.save(figure);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves
    CommandLineParser parser;
    parser.add_option({{"data"}, "MNE-CPP test data <dir>.", "dir", appDir + "/../resources/data/mne-cpp-test-data"});
    parser.process(argc, argv, "ex_fwd_api", MNE_CPP_VERSION);
    const std::string data = parser.value("data");
    const std::string coilDefs = appDir + "/../resources/general/coilDefinitions/coil_def.dat";
    const TemporaryDirectory tmp("ex_fwd_api");
    bool ok = tmp.is_valid();

    const std::string rawFile = data + "/MEG/sample/sample_audvis_trunc_raw.fif";
    const Raw raw = read_raw_fif(rawFile).value();
    std::vector<ChannelInfo> meg;
    std::vector<ChannelInfo> goodMeg;
    std::vector<ChannelInfo> eeg;
    for (const ChannelInfo& ch : raw.info.chs) {
        if (ch.kind == FIFFV_MEG_CH) {
            meg.push_back(ch);
            if (!std::ranges::contains(raw.info.bads, ch.ch_name)) {
                goodMeg.push_back(ch);
            }
        } else if (ch.kind == FIFFV_EEG_CH) {
            eeg.push_back(ch);
        }
    }

    // One dipole in head coordinates, used by the single-dipole checks below.
    const Vector3f rd(0.01f, -0.02f, 0.05f);
    const Vector3f Q = Vector3f(0.3f, -0.4f, 0.866f).normalized();

    //! [fwd_coil_set_usage]
    auto templates = SensorCoilSet::read_coil_defs(path_from_utf8(coilDefs)); // integration points per coil type
    auto coils = templates->create_meg_coils(meg, static_cast<int>(meg.size()), FWD_COIL_ACCURACY_ACCURATE, raw.info.dev_head_t);
    const SensorCoil& first = *coils->coils[0]; // MEG 0113 in head coordinates
    //! [fwd_coil_set_usage]
    // mne _create_meg_coils(accurate): 3012 planar gradiometer, 8 points, r0 (-106.15, 29.14, -14.73) mm
    ok &= expect(coils->ncoil() == 306 && first.type == 3012 && first.np == 8 && coils->is_planar_coil_type(first.type) && (first.r0 - Vector3f(-0.10614990f, 0.02914091f, -0.01472596f)).norm() < 1e-6f,
                 "SensorCoilSet/SensorCoil: 306 accurate MEG coils, MEG0113 a planar gradiometer with 8 points");

    //! [fwd_bem_model_usage]
    auto bem = ConductorModel::fwd_bem_load_homog_surface(path_from_utf8(data + "/subjects/sample/bem/sample-5120-bem.fif"));
    bem->fwd_bem_load_recompute_solution(path_from_utf8(data + "/subjects/sample/bem/sample-5120-bem-sol.fif"), FWD_BEM_LINEAR_COLL, 0);
    bem->fwd_bem_set_head_mri_t(read_trans(path_from_utf8(data + "/MEG/sample/all-trans.fif"), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value());
    bem->fwd_bem_specify_coils(coils.get()); // stores a BEMCoilSolution per coil set in coils->user_data
    VectorXf B(coils->ncoil());
    ConductorModel::fwd_bem_field(rd, Q, *coils, B, bem.get()); // T per A m
    //! [fwd_bem_model_usage]
    // mne.make_forward_dipole with the same BEM: |B| = 2.3646584e-4, B[0] = -7.2922803e-6
    ok &= expect(coils->user_data && coils->user_data->ncoil == 306 && near(B.norm(), 2.3646584e-4, 1e-3) && near(B[0], -7.2922803e-6, 1e-2),
                 "ConductorModel/BEMCoilSolution: single-layer BEM field matches mne.make_forward_dipole");

    //! [fwd_eeg_sphere_model_usage]
    std::unique_ptr<EEGSphereModelSet> models(EEGSphereModelSet::fwd_add_default_eeg_sphere_model(nullptr));
    std::unique_ptr<EEGSphereModel> sphere(models->fwd_select_eeg_sphere_model("Default")); // 4 layers: brain, CSF, skull, scalp
    // Scalp radius 90 mm; 3 Berg-Scherg dipoles approximate the layered potentials
    sphere->fwd_setup_eeg_sphere_model(0.09f, true, 3);
    sphere->r0 = Vector3f(0.0f, 0.0f, 0.04f);
    auto els = SensorCoilSet::create_eeg_els(eeg, static_cast<int>(eeg.size()));
    VectorXf V(els->ncoil());
    EEGSphereModel::fwd_eeg_spherepot_coil(rd, Q, *els, V, sphere.get()); // V per A m
    //! [fwd_eeg_sphere_model_usage]
    // mne.make_sphere_model(r0=(0, 0, 0.04), head_radius=0.09): layers at 81, 82.8, 87.3, 90 mm; |V| = 452.86725
    ok &= expect(sphere->nlayer() == 4 && near(sphere->layers[2].rel_rad, 0.97, 1e-6) && near(sphere->layers[2].sigma, 0.004, 1e-6) && near(V.norm(), 452.86725, 1e-3) && near(V[0], 12.079552, 1e-2),
                 "EEGSphereModel/EEGSphereModelSet/EEGSphereLayer: 4-layer sphere potentials match mne");

    //! [fwd_field_map_usage]
    auto normalCoils = templates->create_meg_coils(goodMeg, static_cast<int>(goodMeg.size()), FWD_COIL_ACCURACY_NORMAL, raw.info.dev_head_t);
    const Vector3f origin(0.0f, 0.0f, 0.04f);
    MatrixX3f surfRr(3, 3);
    surfRr << 0.0f, 0.0f, 0.12f, 0.08f, 0.0f, 0.08f, 0.0f, -0.09f, 0.07f;
    const MatrixX3f surfNn = (surfRr.rowwise() - origin.transpose()).rowwise().normalized();
    auto mapping = FieldMap::computeMegMapping(*normalCoils, surfRr, surfNn, origin); // nvert x nchan
    //! [fwd_field_map_usage]
    // mne _make_surface_mapping(mode="accurate", origin=(0, 0, 0.04)), no projectors: row norms 10.0598, 1.88928, 0.69807
    ok &= expect(mapping && mapping->rows() == 3 && mapping->cols() == 305 && near(mapping->row(0).norm(), 10.059843, 1e-3) && near(mapping->row(1).norm(), 1.8892755, 1e-3) && near(mapping->row(2).norm(), 0.69807071, 1e-3),
                 "FieldMap maps 305 good MEG channels onto surface points like mne");

    //! [compute_fwd_usage]
    // mne_forward_solution --meg --eeg --accurate --label V1-lh.label with sphere models instead of a BEM
    const std::filesystem::path label = tmp.file_path("V1-lh.label"); // the hemisphere is taken from the "-lh.label" suffix
    std::filesystem::copy_file(path_from_utf8(data + "/subjects/sample/label/lh.V1.label"), label);
    auto settings = std::make_shared<ForwardSolverSettings>();
    settings->include_meg = true;
    settings->include_eeg = true;
    settings->accurate = true;
    settings->srcname = data + "/subjects/sample/bem/sample-oct-6-src.fif";
    settings->measname = rawFile;
    settings->mriname = data + "/MEG/sample/all-trans.fif";
    settings->r0 = origin;
    settings->eeg_sphere_rad = 0.09f;
    settings->mindist = 0.0f;
    settings->filter_spaces = false;
    settings->labels = {label};
    settings->nlabel = 1;
    settings->solname = utf8_from_path(tmp.file_path("V1-fwd.fif"));
    settings->pInfo = std::make_shared<Info>(raw.info);
    settings->checkIntegrity();
    auto fwd = std::make_shared<ForwardSolver>(settings)->calculateFwd();
    const std::filesystem::path solPath = mne::path_from_utf8(settings->solname);
    const bool written = fwd->write(solPath).has_value();
    //! [compute_fwd_usage]
    // mne _compute_forwards_meeg on the 78 V1 sources: |G| of source 0, x component, over 306 MEG channels
    ok &= expect(fwd && fwd->nsource == 78 && fwd->sol.data.rows() == 366 && near(fwd->sol.data.col(0).head(306).norm(), 1.2455023232288232e-3, 1e-4),
                 "ForwardSolver: 78 V1 sources, 366 channels, sphere-model gain matches mne");

    //! [fwd_read_usage]
    const Forward back(solPath);                         // all 366 rows, like mne.read_forward_solution
    const Forward good(solPath, {.exclude_bads = true}); // without the channels marked bad
    //! [fwd_read_usage]
    ok &= expect(written && back.nsource == 78 && back.nchan == 366 && good.nchan == 364 && (back.sol.data - fwd->sol.data).norm() <= 1e-6 * fwd->sol.data.norm(),
                 "Forward reads all 366 rows back; exclude_bads drops the 2 bads");

    //! [fwd_figures]
    // The two head models and the dipole, and its magnetometer field in both; the sphere field with Sarvas' formula
    if (viz::FigureWriter::enabled()) {
        Vector3f sphereOrigin = origin;
        VectorXf sphereField(coils->ncoil());
        ConductorModel::fwd_sphere_field(rd, Q, *coils, sphereField, sphereOrigin.data());
        const mne::Transform mriHead = read_trans(path_from_utf8(data + "/MEG/sample/all-trans.fif"), FIFFV_COORD_MRI, FIFFV_COORD_HEAD).value();
        write_model_figure(path_from_utf8(data + "/subjects/sample/bem/sample-5120-bem.fif"), mriHead, raw.info, rd, Q, sphere->r0, 0.09f);
        write_field_figure(raw.info, meg, sphereField, B, rd);
    }
    //! [fwd_figures]

    std::println("{}", ok ? "All fwd checks passed." : "fwd checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
