//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Read a forward solution and show its source space with the FreeSurfer parcellation in 3D.
 *
 * With MNE_CPP_FIGURE_DIR set, the parcellation and the source space coloured by parcel are rendered on the CPU
 * (BrainSnapshot) and written as a figure, and the example exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/3d/view/brainview.h>
#include <mne/viz/backends/qt/3d/model/braintreemodel.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/dataloader.h>
#include <mne/viz/brain/meshfactory.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>

#include <mne/fs/freesurfer_surface_set.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fwd/fwd_solution.h>
#include <mne/base/log.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QVector3D>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * Renders the parcellation on the surfaces and the source points of the forward solution, each coloured by the
 * parcel of its vertex, and writes them as a figure.
 *
 * @param[in] surfaces      Both hemispheres.
 * @param[in] annotations   The parcellation of both hemispheres.
 * @param[in] atlas         Name of the parcellation, for the caption.
 * @param[in] fwdPath       The forward solution, whose source space is shown.
 *
 * @return Whether the figure was written.
 */
bool writeSourceSpaceFigure(FreeSurferSurfaceSet& surfaces, FreeSurferAnnotationSet& annotations, const std::string& atlas, const std::filesystem::path& fwdPath)
{
    const FwdSourceSpaces sourceSpace = DataLoader::loadSourceSpace(fwdPath);
    if (sourceSpace.size() < 2 || surfaces.size() < 2) {
        return false;
    }
    const std::string type = surfaces.surf();
    BrainSnapshot snapshot;
    int sources = 0;
    int parcels = 0;
    for (auto& [hemi, surface] : surfaces.data()) {
        const std::string hemiName = hemi == 0 ? "lh" : "rh";
        auto brainSurface = std::make_shared<BrainSurface>();
        brainSurface->fromSurface(surface);
        brainSurface->setHemi(hemi);
        brainSurface->setTissueType(BrainSurface::TissueBrain);
        const auto annotation = annotations.data().find(hemi);
        if (annotation == annotations.data().end() || hemi > 1) {
            return false;
        }
        brainSurface->addAnnotation(annotation->second);
        snapshot.set_surface(std::format("{}_{}", hemiName, type), brainSurface);

        // Colour of each parcel by label id, and the source points of each parcel
        const FreeSurferColorTable& table = annotation->second.getColortable();
        std::map<int, Color> colors;
        for (int c = 0; c < table.numEntries; ++c) {
            colors.emplace(table.table(c, 4), Color{static_cast<std::uint8_t>(table.table(c, 0)), static_cast<std::uint8_t>(table.table(c, 1)), static_cast<std::uint8_t>(table.table(c, 2))});
        }
        const Eigen::VectorXi& labelIds = annotation->second.getLabelIds();
        const FwdSourceSpace& space = sourceSpace[hemi];
        std::map<int, std::vector<Eigen::Vector3f>> byParcel;
        for (Eigen::Index i = 0; i < space.vertno.size(); ++i) {
            const int vertex = space.vertno(i);
            if (vertex < 0 || vertex >= space.rr.rows()) {
                continue;
            }
            const int label = vertex < labelIds.size() ? labelIds(vertex) : -1;
            byParcel[colors.contains(label) ? label : -1].emplace_back(space.rr.row(vertex).transpose());
            ++sources;
        }
        for (const auto& [label, positions] : byParcel) {
            const auto color = colors.find(label);
            snapshot.set_surface(std::format("srcsp_{}_{}", hemiName, label),
                                 MeshFactory::createBatchedSpheres(positions, 0.0012f, color != colors.end() ? color->second : Color{128, 128, 128}));
            parcels += label >= 0 ? 1 : 0;
        }
    }
    snapshot.view().surfaceType = type;
    snapshot.view().overlayMode = ModeAnnotation;
    snapshot.set_background(Color::white());
    // Both panels at the scale of the brain
    Eigen::Vector3f low = Eigen::Vector3f::Constant(std::numeric_limits<float>::max());
    Eigen::Vector3f high = Eigen::Vector3f::Constant(std::numeric_limits<float>::lowest());
    for (const char* key : {"lh_", "rh_"}) {
        const auto surface = snapshot.surfaces().find(key + type);
        if (surface != snapshot.surfaces().end()) {
            Eigen::Vector3f surfaceLow;
            Eigen::Vector3f surfaceHigh;
            surface->second->boundingBox(surfaceLow, surfaceHigh);
            low = low.cwiseMin(surfaceLow);
            high = high.cwiseMax(surfaceHigh);
        }
    }
    snapshot.set_camera((low + high) * 0.5f, (high - low).maxCoeff());

    // The parcellation, then the source points without the surfaces from the left and from above
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    constexpr double kWidth = 400.0;
    constexpr double kHeight = 400.0;
    constexpr double kTitle = 30.0;
    Canvas canvas(3 * kWidth, kTitle + kHeight, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    struct Panel
    {
        ViewPreset preset;
        bool surfaces;
        bool rightSources;
        std::string title;
    };
    const std::array<Panel, 3> panels{{{ViewPreset::Left, true, false, std::format("{} parcellation on the {} surface", atlas, type)},
                                       {ViewPreset::Left, false, false, "left source points by parcel, from the left"},
                                       {ViewPreset::Top, false, true, "source points by parcel, from above"}}};
    for (std::size_t i = 0; i < panels.size(); ++i) {
        snapshot.view().preset = static_cast<int>(panels[i].preset);
        snapshot.view().visibility.lh = snapshot.view().visibility.rh = panels[i].surfaces;
        snapshot.view().visibility.sourceSpace = !panels[i].surfaces;
        for (auto& [key, surface] : snapshot.surfaces()) {
            if (key.starts_with("srcsp_rh_")) {
                surface->setVisible(panels[i].rightSources);
            }
        }
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
        const double left = static_cast<double>(i) * kWidth;
        canvas.draw_image(Rect{left, kTitle, kWidth, kHeight}, image, true);
        canvas.set_pen(Color{51, 51, 51});
        canvas.draw_text(Rect{left, 0.0, kWidth, kTitle}, Align::HCenter | Align::VCenter, panels[i].title);
    }
    const std::filesystem::path written = FigureWriter::save(
        canvas.take(), "source_space",
        std::format("The {} parcellation on the {} surfaces (left) and the {} source points of the forward solution, each coloured by the parcel of its "
                    "vertex ({} parcels with sources), the left hemisphere from the left and both from above.",
                    atlas, type, sources, parcels));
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
    parser.setApplicationDescription("Read Forward and Visualize in 3D Example");
    parser.addHelpOption();

    QCommandLineOption fwdFileOption("fwd", "Path to the forward solution <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif");
    QCommandLineOption surfOption("surfType", "Surface type <type>.", "type", "orig");
    QCommandLineOption annotOption("annotType", "Annotation type <type>.", "type", "aparc.a2009s");
    QCommandLineOption subjectOption("subject", "Selected subject <subject>.", "subject", "sample");
    QCommandLineOption subjectPathOption("subjectPath", "Selected subject path <subjectPath>.", "subjectPath", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects");
    QCommandLineOption hemiOption("hemi", "Selected hemisphere <hemi>.", "hemi", "2");

    parser.addOption(fwdFileOption);
    parser.addOption(surfOption);
    parser.addOption(annotOption);
    parser.addOption(subjectOption);
    parser.addOption(subjectPathOption);
    parser.addOption(hemiOption);

    parser.process(a);

    //Load data
    FwdSolution t_forwardSolution(parser.value(fwdFileOption).toStdU16String());

    // Load surfaces from subject directory
    FreeSurferSurfaceSet t_surfSet(parser.value(subjectOption).toStdString(), parser.value(hemiOption).toInt(), parser.value(surfOption).toStdString(), parser.value(subjectPathOption).toStdU16String());
    FreeSurferAnnotationSet t_annotationSet(parser.value(subjectOption).toStdString(), parser.value(hemiOption).toInt(), parser.value(annotOption).toStdString(), parser.value(subjectPathOption).toStdU16String());

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        const bool written = writeSourceSpaceFigure(t_surfSet, t_annotationSet, parser.value(annotOption).toStdString(), parser.value(fwdFileOption).toStdU16String());
        if (!written) {
            Log::critical("Cannot show the source space of {} with the surfaces of {}", parser.value(fwdFileOption).toStdString(), parser.value(subjectOption).toStdString());
        }
        return written ? 0 : 1;
    }

    BrainView* pBrainView = new BrainView();
    BrainTreeModel* pModel = new BrainTreeModel();
    pBrainView->setModel(pModel);

    for (auto it = t_surfSet.data().cbegin(); it != t_surfSet.data().cend(); ++it) {
        int hIdx = it->first;
        QString hemi = (it->second.hemi() == 0) ? "lh" : "rh";
        QString surfType = QString::fromStdString(it->second.surf().empty() ? "inflated" : it->second.surf());
        pModel->addSurface(parser.value(subjectOption), hemi, surfType, it->second);
        if (t_annotationSet.size() > hIdx)
            pModel->addAnnotation(parser.value(subjectOption), hemi, t_annotationSet[hIdx]);
    }

    // Load source space from forward solution file for visualization
    pBrainView->loadSourceSpace(parser.value(fwdFileOption).toStdU16String());

    //Visualize result in 3D
    pBrainView->show();

    return a.exec();
}
