//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.5
 * @date     July, 2020
 * @brief    Coregistration workflow: fit digitizer points to the head surface with ICP
 *
 * With MNE_CPP_FIGURE_DIR set, the digitizer points on the head surface before and after ICP are rendered on the
 * CPU (BrainSnapshot) and written as a figure, and the example exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mne/core/dig_point_set.h"
#include "mne/core/dig_point.h"
#include "mne/core/transform.h"
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/surface/surface_projector.h>
#include <mne/fwd/surface/coregistration.h>
#include <mne/viz/backends/qt/3d/view/brainview.h>
#include <mne/viz/backends/qt/3d/model/braintreemodel.h>
#include <mne/viz/backends/qt/3d/model/items/digitizersettreeitem.h>
#include <mne/viz/backends/qt/3d/model/items/bem_tree_item.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/meshfactory.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_dig_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QMainWindow>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// Eigen
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/** Distance classes of the digitizer points to the scalp, as drawn. */
struct DistanceClass
{
    float limit;       /**< Upper bound in metres. */
    Color color;       /**< Colour of the points. */
    const char* label; /**< Legend entry. */
};

constexpr std::array<DistanceClass, 3> kDistanceClasses{{{0.002f, Color{40, 170, 60}, "within 2 mm of the scalp"},
                                                         {0.005f, Color{240, 160, 30}, "2 to 5 mm"},
                                                         {std::numeric_limits<float>::max(), Color{210, 40, 40}, "more than 5 mm"}}};

//=============================================================================================================
/**
 * Moves points from head into MRI coordinates and measures their distance to the scalp.
 *
 * @param[in] surface        The scalp.
 * @param[in] points         Points in head coordinates, one per row.
 * @param[in] transHeadMri   Head to MRI transformation.
 * @param[out] distances     Distance of each point to the scalp in metres.
 *
 * @return The points in MRI coordinates.
 */
MatrixX3f toMri(SurfaceProjector& surface, const MatrixXf& points, const mne::Transform& transHeadMri, VectorXf& distances)
{
    const MatrixX3f mri = transHeadMri.apply_trans(MatrixX3f(points));
    MatrixXf onSurface;
    VectorXi nearest;
    distances.setZero(mri.rows());
    if (surface.find_closest_on_surface(MatrixXf(mri), static_cast<int>(mri.rows()), onSurface, nearest, distances)) {
        distances = distances.cwiseAbs();
    }
    return mri;
}

//=============================================================================================================
/**
 * Renders the head surface with the digitizer points after the fiducial alignment and after ICP, each point
 * coloured by its distance to the scalp, and writes them as a figure.
 *
 * @param[in] head        The scalp, in MRI coordinates.
 * @param[in] surface     The scalp, to measure distances.
 * @param[in] points      The head shape points in head coordinates, one per row.
 * @param[in] fiducials   Head to MRI transformation after aligning the fiducials.
 * @param[in] icp         Head to MRI transformation after ICP.
 * @param[in] fitted      Number of points ICP fitted, those not discarded as outliers.
 * @param[in] maxDist     Distance beyond which points were discarded, in metres.
 *
 * @return Whether the figure was written.
 */
bool writeCoregistrationFigure(const BEMSurface& head, SurfaceProjector& surface, const MatrixXf& points, const mne::Transform& fiducials,
                               const mne::Transform& icp, Index fitted, float maxDist)
{
    auto scalp = std::make_shared<BrainSurface>();
    scalp->fromBemSurface(head, Color{230, 190, 160});
    scalp->setTissueType(BrainSurface::TissueSkin);
    Eigen::Vector3f low;
    Eigen::Vector3f high;
    scalp->boundingBox(low, high);

    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const Color text{230, 230, 230};
    constexpr double kWidth = 440.0;
    constexpr double kHeight = 360.0;
    constexpr double kLegend = 36.0;
    constexpr double kTitle = 28.0;
    Canvas canvas(2 * kWidth, kLegend + 2 * (kTitle + kHeight), Color::black());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    double x = 12.0;
    for (const DistanceClass& distance : kDistanceClasses) {
        canvas.set_pen(distance.color);
        canvas.set_brush(Brush::solid(distance.color));
        canvas.draw_ellipse({x + 6.0, kLegend / 2.0}, 6.0, 6.0);
        canvas.set_pen(text);
        canvas.draw_text(Rect{x + 18.0, 0.0, 240.0, kLegend}, Align::Left | Align::VCenter, distance.label);
        x += 40.0 + metrics.advance(font, distance.label);
    }

    const std::array<std::pair<const mne::Transform*, const char*>, 2> fits{{{&fiducials, "fiducials aligned"}, {&icp, "after ICP"}}};
    std::array<double, 2> rms{};
    for (std::size_t row = 0; row < fits.size(); ++row) {
        VectorXf distances;
        const MatrixX3f mri = toMri(surface, points, *fits[row].first, distances);
        rms[row] = std::sqrt(static_cast<double>(distances.squaredNorm()) / static_cast<double>(std::max<Index>(distances.size(), 1)));

        // The scalp translucent, as in the brain view, so points inside it show as well
        BrainSnapshot snapshot;
        snapshot.set_surface("bem_head", scalp);
        for (std::size_t c = 0; c < kDistanceClasses.size(); ++c) {
            std::vector<Eigen::Vector3f> inClass;
            inClass.reserve(static_cast<std::size_t>(mri.rows()));
            const float lower = c == 0 ? -1.0f : kDistanceClasses[c - 1].limit;
            for (Index i = 0; i < mri.rows(); ++i) {
                if (distances(i) > lower && distances(i) <= kDistanceClasses[c].limit) {
                    inClass.emplace_back(mri.row(i).transpose());
                }
            }
            snapshot.set_surface(std::format("dig_extra_{}", c), MeshFactory::createBatchedSpheres(inClass, 0.0025f, kDistanceClasses[c].color));
        }
        snapshot.view().visibility.dig = snapshot.view().visibility.digExtra = true;
        snapshot.view().bemShader = ShaderMode::Holographic;
        snapshot.set_camera((low + high) * 0.5f, (high - low).maxCoeff());

        const double top = kLegend + static_cast<double>(row) * (kTitle + kHeight);
        const std::array<std::pair<ViewPreset, const char*>, 2> views{{{ViewPreset::Front, "from the front"}, {ViewPreset::Left, "from the left"}}};
        for (std::size_t i = 0; i < views.size(); ++i) {
            snapshot.view().preset = static_cast<int>(views[i].first);
            const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
            const double left = static_cast<double>(i) * kWidth;
            canvas.draw_image(Rect{left, top + kTitle, kWidth, kHeight}, image, true);
            canvas.set_pen(text);
            canvas.draw_text(Rect{left, top, kWidth, kTitle}, Align::HCenter | Align::VCenter,
                             std::format("{}, {}: RMS distance {:.1f} mm", fits[row].second, views[i].second, 1000.0 * rms[row]));
        }
    }
    const std::filesystem::path written = FigureWriter::save(
        canvas.take(), "coregistration",
        std::format("The {} digitizer points on the scalp of 'sample', coloured by their distance to it: after aligning the fiducials (top, RMS {:.1f} mm) "
                    "and after ICP of the {} points within {:g} mm (bottom, RMS {:.1f} mm).",
                    points.rows(), 1000.0 * rms[0], fitted, 1000.0 * maxDist, 1000.0 * rms[1]));
    return !written.empty();
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================
/**
 * The function main marks the entry point of the program.
 * By default, main has the storage class extern.
 *
 * @param[in] argc (argument count) is an integer that indicates how many arguments were entered on the command line when the program was started.
 * @param[in] argv (argument vector) is an array of pointers to arrays of character objects. The array objects are null-terminated strings, representing the arguments that were entered on the command line when the program was started.
 * @return the value that was set to exit() (which is 0 if exit() is called via quit()).
 */
int main(int argc, char* argv[])
{
#ifdef STATICBUILD
// Q_INIT_RESOURCE(mne_disp3d);
#endif

    QApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Example Coregistration");
    parser.addHelpOption();

    QCommandLineOption digOption("dig", "The destination point set", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif");
    QCommandLineOption bemOption("bem", "The bem file", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-head.fif");
    QCommandLineOption transOption("trans", "The MRI-Head transformation file", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif");
    QCommandLineOption scaleOption("scale", "Weather to scale during the registration or not", "bool", "false");
    QCommandLineOption tolOption("tol", "The convergence limit for the icp algorithm.", "float", "0.001");
    QCommandLineOption distOption("dist", "The maximum distance between digitizer and head shape in mm.", "float", "0.02");
    QCommandLineOption iterOption("iter", "The maximum number of icp iterations.", "int", "20");

    parser.addOption(digOption);
    parser.addOption(bemOption);
    parser.addOption(scaleOption);
    parser.addOption(transOption);
    parser.addOption(tolOption);
    parser.addOption(distOption);
    parser.addOption(iterOption);

    parser.process(a);

    // get cli parameters
    QFile t_fileTrans(parser.value(transOption));

    bool bScale = false;
    if (parser.value(scaleOption) == "false" || parser.value(scaleOption) == "0") {
        bScale = false;
    } else if (parser.value(scaleOption) == "true" || parser.value(scaleOption) == "1") {
        bScale = true;
    }

    float fTol = parser.value(tolOption).toFloat();
    float fMaxDist = parser.value(distOption).toFloat();
    int iMaxIter = parser.value(iterOption).toInt();

    // read Trans
    const mne::Transform transHeadMriRef = read_trans(t_fileTrans.fileName().toStdU16String(), FIFFV_COORD_HEAD, FIFFV_COORD_MRI).value();

    // read Bem
    BEMSurfaceSet bemHead(parser.value(bemOption).toStdU16String());
    std::shared_ptr<BEMSurface> bemSurface = std::make_shared<BEMSurface>(bemHead[0]);
    std::shared_ptr<SurfaceProjector> mneSurfacePoints = std::make_shared<SurfaceProjector>(*bemSurface);

    // read digitizer data
    const DigPointSet dig = read_dig_fif(parser.value(digOption).toStdString()).value();
    DigPointSet digSetSrc = dig.pick_types({FIFFV_POINT_CARDINAL}); // Fiducials Head-Space
    DigPointSet digSetDst = digSetSrc;
    digSetDst.apply_transform(transHeadMriRef);
    DigPointSet digSetHsp = dig.pick_types({FIFFV_POINT_CARDINAL, FIFFV_POINT_HPI, FIFFV_POINT_EXTRA, FIFFV_POINT_EEG}); // Head shape points Head-Space

    // Initial Fiducial Alignment
    // Declare variables
    Matrix3f matSrc(digSetSrc.size(), 3);
    Matrix3f matDst(digSetDst.size(), 3);
    Matrix4f matTrans;
    Vector3f vecWeights(digSetSrc.size()); // LPA, Nasion, RPA
    float fScale = 1.0f;

    // get coordinates
    for (int i = 0; i < std::ssize(digSetSrc); ++i) {
        matSrc(i, 0) = digSetSrc[i].r[0];
        matSrc(i, 1) = digSetSrc[i].r[1];
        matSrc(i, 2) = digSetSrc[i].r[2];
        matDst(i, 0) = digSetDst[i].r[0];
        matDst(i, 1) = digSetDst[i].r[1];
        matDst(i, 2) = digSetDst[i].r[2];

        // set standart weights
        if (digSetSrc[i].ident == FIFFV_POINT_NASION) {
            vecWeights(i) = 10.0;
        } else {
            vecWeights(i) = 1.0;
        }
    }

    // align fiducials
    if (!mne::Coregistration::fitMatchedPoints(matSrc, matDst, matTrans, fScale, bScale, vecWeights)) {
        Log::warning("Point cloud registration not succesfull.");
    }

    fiff_int_t iFrom = digSetSrc[0].coord_frame;
    fiff_int_t iTo = bemSurface->coord_frame;
    mne::Transform transHeadMri(iFrom, iTo, matTrans);
    const mne::Transform transHeadMriFiducials = transHeadMri;

    // Prepare Icp:
    VectorXf vecWeightsICP(digSetHsp.size()); // Weigths vector
    MatrixXf matHsp(digSetHsp.size(), 3);

    for (int i = 0; i < std::ssize(digSetHsp); ++i) {
        matHsp(i, 0) = digSetHsp[i].r[0];
        matHsp(i, 1) = digSetHsp[i].r[1];
        matHsp(i, 2) = digSetHsp[i].r[2];
        // set standart weights
        if ((digSetHsp[i].kind == FIFFV_POINT_CARDINAL) && (digSetHsp[i].ident == FIFFV_POINT_NASION)) {
            vecWeightsICP(i) = 10.0;
        } else {
            vecWeightsICP(i) = 1.0;
        }
    }

    MatrixXf matHspClean;
    VectorXi vecTake;
    float fRMSE = 0.0;

    // discard outliers
    if (!mne::Coregistration::discard3DPointOutliers(mneSurfacePoints, matHsp, transHeadMri, vecTake, matHspClean, fMaxDist)) {
        Log::warning("Discard outliers was not succesfull.");
    }
    VectorXf vecWeightsICPClean(vecTake.size());

    for (int i = 0; i < vecTake.size(); ++i) {
        vecWeightsICPClean(i) = vecWeightsICP(vecTake(i));
    }

    // icp
    if (!mne::Coregistration::performIcp(mneSurfacePoints, matHspClean, transHeadMri, fRMSE, bScale, iMaxIter, fTol, vecWeightsICPClean)) {
        Log::warning("ICP was not succesfull.");
    }
    Log::info("transHeadMri:");
    transHeadMri.print();
    Log::info("transHeadMriRef:");
    transHeadMriRef.print();

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        const bool written = !bemHead.empty() && writeCoregistrationFigure(bemHead[0], *mneSurfacePoints, matHsp, transHeadMriFiducials, transHeadMri, vecTake.size(), fMaxDist);
        return written ? 0 : 1;
    }

    BrainView* pBrainView = new BrainView();
    BrainTreeModel* pModel = new BrainTreeModel();
    pBrainView->setModel(pModel);
    pModel->addDigitizerData(digSetSrc.points());
    pModel->addDigitizerData(digSetHsp.points());

    // Add BEM surfaces
    for (std::size_t i = 0; i < bemHead.size(); ++i) {
        pModel->addBemSurface("Sample", "Head", bemHead[i]);
    }

    pBrainView->show();

    return a.exec();
}
