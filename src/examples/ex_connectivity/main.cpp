//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Johannes Vorwerk <j.vorw01@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Faris Yahya <mfarisyahya@gmail.com>
 * @since    0.1.0
 * @date     July, 2016
 * @brief    Sensor- or source-level functional connectivity of averaged MEG/EEG data with a selectable metric, shown as a 3D network.
 *
 * With MNE_CPP_FIGURE_DIR set, the network of the chosen metric is rendered on the CPU (BrainSnapshot) next to its
 * connectivity matrix and written as a figure, and the example exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "connectivitysettingsmanager.h"
#include <mne/base/base.h>
#include <mne/connectivity/connectivity.h>
#include <mne/core/core.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCommandLineParser>
#include <QSettings>
#include <QFile>
#include <QObject>
#include <QVariant>
#include <QDir>
#include <QMatrix4x4>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;
using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * Appends the commands of @p panel to @p figure, moved by (x, y).
 *
 * @param[in, out] figure   The figure.
 * @param[in] panel         The panel.
 * @param[in] x             Left edge of the panel in the figure.
 * @param[in] y             Top edge of the panel in the figure.
 */
void place(DisplayList& figure, const DisplayList& panel, double x, double y)
{
    const mne::viz::Affine2D shift = mne::viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/**
 * Renders a network from above, its edges above a threshold, over the translucent inflated surfaces.
 *
 * @param[in] network     The network, normalized.
 * @param[in] surfaces    The inflated surfaces the nodes lie on, or none for sensor-level networks.
 * @param[in] threshold   Edges with smaller weights are not drawn.
 * @param[in] width       Width in logical pixels.
 * @param[in] height      Height in logical pixels.
 *
 * @return The image, at twice the size.
 */
std::shared_ptr<const Image> renderNetwork(const ConnectivityNetwork& network, FreeSurferSurfaceSet* surfaces, double threshold, int width, int height)
{
    NetworkObject glyphs;
    glyphs.load(network);
    glyphs.setThreshold(threshold);
    BrainSnapshot snapshot;
    if (surfaces) {
        for (auto& [hemi, surface] : surfaces->data()) {
            auto brainSurface = std::make_shared<BrainSurface>();
            brainSurface->fromSurface(surface);
            brainSurface->setHemi(hemi);
            brainSurface->setTissueType(BrainSurface::TissueBrain);
            brainSurface->translateX(-surface.offset().x()); // where the node positions put the hemisphere
            snapshot.set_surface(std::format("{}_inflated", hemi == 0 ? "lh" : "rh"), brainSurface);
        }
    }
    snapshot.view().surfaceType = "inflated";
    snapshot.view().brainShader = ShaderMode::Holographic;
    snapshot.view().visibility.network = true;
    snapshot.view().preset = static_cast<int>(ViewPreset::Top);
    snapshot.scene().network = &glyphs;
    Eigen::Vector3f low = Eigen::Vector3f::Constant(std::numeric_limits<float>::max());
    Eigen::Vector3f high = Eigen::Vector3f::Constant(std::numeric_limits<float>::lowest());
    for (const NetworkNode& node : network.nodes()) {
        low = low.cwiseMin(node.position());
        high = high.cwiseMax(node.position());
    }
    if (!network.nodes().empty()) {
        snapshot.set_camera((low + high) * 0.5f, (high - low).maxCoeff());
    }
    return std::make_shared<const Image>(snapshot.render(width, height, 2.0));
}

//=============================================================================================================
/**
 * @param[in] network   The network.
 * @param[in] title     Title above the matrix.
 *
 * @return The weight of every pair of nodes as an image plot.
 */
ImagePlot matrixPlot(const ConnectivityNetwork& network, const std::string& title)
{
    const Eigen::MatrixXd weights = network.connectivity_matrix();
    const Eigen::MatrixXd rowMajor = weights.transpose(); // Eigen stores columns; ImagePlot reads rows
    ImagePlot plot;
    plot.set_data(static_cast<int>(weights.rows()), static_cast<int>(weights.cols()), std::vector<double>(rowMajor.data(), rowMajor.data() + rowMajor.size()));
    plot.set_colormap("Viridis");
    plot.set_color_range(0.0, 1.0);
    plot.set_title(title);
    plot.set_x_label("node");
    plot.set_y_label("node");
    plot.set_colorbar_label("weight");
    return plot;
}

//=============================================================================================================
/**
 * Writes the network from above next to its connectivity matrix.
 *
 * @param[in] network     The network, normalized.
 * @param[in] surfaces    The inflated surfaces the nodes lie on, or none for sensor-level networks.
 * @param[in] trials      Number of trials it was computed from.
 *
 * @return Whether the figure was written.
 */
bool writeNetworkFigure(const ConnectivityNetwork& network, FreeSurferSurfaceSet* surfaces, int trials)
{
    constexpr double kThreshold = 0.9;
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 450.0;
    constexpr double kTitle = 30.0;
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const auto [lower, upper] = network.frequency_range();
    Canvas canvas(kWidth + kHeight, kTitle + kHeight, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    canvas.draw_image(Rect{0.0, kTitle, kWidth, kHeight}, renderNetwork(network, surfaces, kThreshold, static_cast<int>(kWidth), static_cast<int>(kHeight)), true);
    canvas.set_pen(Color{51, 51, 51});
    canvas.draw_text(Rect{0.0, 0.0, kWidth, kTitle}, Align::HCenter | Align::VCenter,
                     std::format("{} network from above, weights >= {:g}", network.method(), kThreshold));
    DisplayList figure = canvas.take();
    place(figure, matrixPlot(network, std::format("{} matrix, {:g} to {:g} Hz", network.method(), lower, upper)).render(kHeight, kHeight + kTitle, metrics, font),
          kWidth, 0.0);
    const auto strong = (network.connectivity_matrix(EdgeSet::full, false).array() >= kThreshold).count();
    const std::filesystem::path written = FigureWriter::save(
        figure, "network",
        std::format("{} connectivity of {} {} nodes from {} trials, averaged over {:g} to {:g} Hz and normalized: the {} {} with weights of at least {:g} "
                    "from above (left) and all node pairs (right).",
                    network.method(), network.nodes().size(), surfaces ? "source" : "sensor", trials, lower, upper, strong, strong == 1 ? "edge" : "edges",
                    kThreshold));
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
    QApplication a(argc, argv);
    QApplication::addLibraryPath(QApplication::applicationDirPath() + "/../lib");

    QCommandLineParser parser;
    parser.setApplicationDescription("Connectivity Example");
    parser.addHelpOption();

    QCommandLineOption rawFileOption("fileIn", "The input file <in>.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption eventsFileOption("eve", "Path to the event <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif");
    QCommandLineOption fwdOption("fwd", "Path to forwad solution <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif");
    QCommandLineOption subjectOption("subject", "Selected subject <subject>.", "subject", "sample");
    QCommandLineOption subjectPathOption("subjectPath", "Selected subject path <subjectPath>.", "subjectPath", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects");
    QCommandLineOption covFileOption("cov", "Path to the covariance <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif");
    QCommandLineOption annotOption("annotType", "FreeSurferAnnotation <type> (for source level usage only).", "type", "aparc.a2009s");

    QCommandLineOption sourceLocOption("doSourceLoc", "Do source localization (for source level usage only).", "doSourceLoc", "true");
    QCommandLineOption clustOption("doClust", "Do clustering of source space (for source level usage only).", "doClust", "true");
    QCommandLineOption sourceLocMethodOption("sourceLocMethod", "Inverse estimation <method> (for source level usage only), i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM");
    QCommandLineOption connectMethodOption("connectMethod", "Connectivity <method>, i.e., 'COR', 'XCOR.", "method", "IMAGCOH");
    QCommandLineOption snrOption("snr", "The SNR <value> used for computation (for source level usage only).", "value", "3.0");
    QCommandLineOption evokedIndexOption("aveIdx", "The average <index> to choose from the average file.", "index", "1");
    QCommandLineOption chTypeOption("chType", "The channel <type> (for sensor level usage only), i.e. 'eeg' or 'meg'.", "type", "meg");
    QCommandLineOption coilTypeOption("coilType", "The coil <type> (for sensor level usage only), i.e. 'grad' or 'mag'.", "type", "grad");
    QCommandLineOption tMinOption("tmin", "The time minimum value for averaging in seconds relativ to the trigger onset.", "value", "-0.1");
    QCommandLineOption tMaxOption("tmax", "The time maximum value for averaging in seconds relativ to the trigger onset.", "value", "0.4");

    parser.addOption(annotOption);
    parser.addOption(subjectOption);
    parser.addOption(subjectPathOption);
    parser.addOption(fwdOption);
    parser.addOption(sourceLocOption);
    parser.addOption(clustOption);
    parser.addOption(covFileOption);
    parser.addOption(connectMethodOption);
    parser.addOption(sourceLocMethodOption);
    parser.addOption(snrOption);
    parser.addOption(evokedIndexOption);
    parser.addOption(coilTypeOption);
    parser.addOption(chTypeOption);
    parser.addOption(eventsFileOption);
    parser.addOption(rawFileOption);
    parser.addOption(tMinOption);
    parser.addOption(tMaxOption);

    QCommandLineOption backendOption("backend", "Window of the brain scene: qt or sdl.", "name", "qt");
    parser.addOption(backendOption);

    parser.process(a);

    // Init from arguments
    QString sConnectivityMethod = parser.value(connectMethodOption);
    QString sAnnotType = parser.value(annotOption);
    QString sSubj = parser.value(subjectOption);
    QString sSubjDir = parser.value(subjectPathOption);
    QString sFwd = parser.value(fwdOption);
    QString sCov = parser.value(covFileOption);
    QString sSourceLocMethod = parser.value(sourceLocMethodOption);
    QString sCoilType = parser.value(coilTypeOption);
    QString sChType = parser.value(chTypeOption);
    QString sEve = parser.value(eventsFileOption);
    QString sRaw = parser.value(rawFileOption);
    float fTMin = parser.value(tMinOption).toFloat();
    float fTMax = parser.value(tMaxOption).toFloat();
    double dSnr = parser.value(snrOption).toDouble();
    int iEvent = parser.value(evokedIndexOption).toInt();

    bool bDoSourceLoc = false;
    bool bDoClust = false;
    if (parser.value(sourceLocOption) == "false" || parser.value(sourceLocOption) == "0") {
        bDoSourceLoc = false;
    } else if (parser.value(sourceLocOption) == "true" || parser.value(sourceLocOption) == "1") {
        bDoSourceLoc = true;
    }

    if (parser.value(clustOption) == "false" || parser.value(clustOption) == "0") {
        bDoClust = false;
    } else if (parser.value(clustOption) == "true" || parser.value(clustOption) == "1") {
        bDoClust = true;
    }

    //Set parameters
    QList<MatrixXd> matDataList;
    MatrixXi events;
    RowVectorXi picks;

    Forward t_clusteredFwd;
    Forward t_Fwd;

    FreeSurferSurfaceSet tSurfSetInflated(sSubj.toStdString(), 2, "inflated", sSubjDir.toStdU16String());
    FreeSurferAnnotationSet tAnnotSet(sSubj.toStdString(), 2, sAnnotType.toStdString(), sSubjDir.toStdU16String());


    bool keep_comp = false;
    fiff_int_t dest_comp = 0;

    // Create sensor level data
    Raw raw = read_raw_fif(sRaw.toStdString()).value();

    int samplesToCutOut = (abs(fTMin) + 0.0) * raw.info.sfreq;
    QSharedPointer<ConnectivitySettingsManager> pConnectivitySettingsManager = QSharedPointer<ConnectivitySettingsManager>::create();

    // Select bad channels
    //raw.info.bads << "MEG 2412" << "MEG 2413";

    // Setup compensators and projectors so they get applied while reading
    raw.activate_projections();
    if (!keep_comp)
        raw.apply_gradient_compensation(dest_comp).value();

    // Read the events
    events = read_events(sEve.toStdU16String()).value().events;

    // Read the epochs and reject bad epochs. Note, that SSPs are automatically applied to the data if activate_projections() was called beforehand.
    mne::StringList exludeChs;
    //exludeChs << "EOG 061" << "EOG 063";

    std::map<std::string, double> mapReject;
    mapReject.emplace("eog", 100e-06);
    mapReject.emplace("grad", 3000e-13);
    mapReject.emplace("mag", 3.5e-12);

    Epochs data = Epochs::readEpochs(raw,
                                     events, //events.block(0,0,400,events.cols()),
                                     fTMin,
                                     fTMax,
                                     iEvent,
                                     mapReject,
                                     exludeChs);
    data.dropRejected();

    QPair<float, float> pair(fTMin, 0.0f);
    data.applyBaselineCorrection(pair);

    // Average epochs. Do not use SSPs.
    Evoked evoked = data.average(raw.info,
                                 fTMin,
                                 fTMax);

    SourceEstimate sourceEstimateEvoked;
    VectorXi vDataIndices;

    StringList exclude = raw.info.bads;
    for (const std::string& name : raw.info.ch_names)
        if (name.find("EOG") != std::string::npos)
            exclude.push_back(name);

    if (!bDoSourceLoc) {
        // Pick relevant channels
        if (sChType.contains("EEG", Qt::CaseInsensitive)) {
            picks = raw.info.pick_types(false, true, false, {}, exclude);
        } else if (sCoilType.contains("grad", Qt::CaseInsensitive)) {
            // Only pick every second gradiometer which are not marked as bad.
            RowVectorXi picksTmp = raw.info.pick_types("grad", false, false, {}, exclude);
            picks.resize(0);

            for (int i = 0; i < picksTmp.cols() - 1; i += 2) {
                picks.conservativeResize(picks.cols() + 1);
                picks(picks.cols() - 1) = picksTmp(i);
            }
        } else if (sCoilType.contains("mag", Qt::CaseInsensitive)) {
            picks = raw.info.pick_types("mag", false, false, {}, exclude);
        }

        // Transform to a more generic data matrix list, pick only channels of interest and remove EOG channel
        MatrixXd matData;
        int iNumberRows = picks.cols(); //picks.cols() 32

        vDataIndices = VectorXi::LinSpaced(iNumberRows, 0, iNumberRows);

        for (int i = 0; i < std::ssize(data); ++i) {
            matData.resize(iNumberRows, data.at(i)->data.cols());

            for (qint32 j = 0; j < iNumberRows; ++j) {
                matData.row(j) = data.at(i)->data.row(picks(j));
            }
            matDataList << matData;
        }

        // Generate network nodes
        pConnectivitySettingsManager->m_settings.setNodePositions(raw.info, picks);
    } else {
        //Create source level data
        t_Fwd = Forward(sFwd.toStdU16String(), {.surf_ori = true});

        // Load data
        SourceEstimate sourceEstimate;

        double lambda2 = 1.0 / pow(dSnr, 2);
        QString method(sSourceLocMethod);

        // regularize noise covariance
        Covariance noise_cov = read_cov(sCov.toStdString()).value();
        noise_cov = noise_cov.regularize(raw.info,
                                         0.05,
                                         0.05,
                                         0.1,
                                         true);

        // Cluster forward solution;
        if (bDoClust) {
            t_clusteredFwd = t_Fwd.cluster_forward_solution(tAnnotSet, 40);
        } else {
            t_clusteredFwd = t_Fwd;
        }

        InverseOperator inverse_operator(raw.info,
                                         t_clusteredFwd,
                                         noise_cov,
                                         0.2f,
                                         0.8f);

        // Compute inverse solution
        MinimumNorm minimumNorm(inverse_operator, lambda2, method.toStdString());
        minimumNorm.doInverseSetup(1, true);

        picks = raw.info.pick_types("all", true, false, {}, exclude);
        data.pick_channels(picks);
        for (int i = 0; i < std::ssize(data); i++) {
            sourceEstimate = minimumNorm.calculateInverse(data.at(i)->data,
                                                          evoked.times[0],
                                                          //0.0f,
                                                          1.0 / raw.info.sfreq,
                                                          true);

            if (sourceEstimate.empty()) {
                printf("Source estimate is empty");
            } else {
                matDataList << sourceEstimate.data;
            }
        }

        MinimumNorm minimumNormEvoked(inverse_operator, lambda2, method.toStdString());
        sourceEstimateEvoked = minimumNormEvoked.calculateInverse(evoked, false);
        pConnectivitySettingsManager->m_matEvoked = evoked.data;
        pConnectivitySettingsManager->m_matEvokedSource = sourceEstimateEvoked.data;

        //Generate network nodes and define ROIs
        /*std::vector<Label> lLabels;
        std::vector<RowVector4i> qListLabelRGBAs;
        StringList lWantedLabels{"G_frontal_inf-Opercular_part-lh", "G_postcentral-lh", "G_precentral-lh", "G_subcentral-lh", "S_central-lh", "G_frontal_inf-Opercular_part-rh", "G_postcentral-rh", "G_precentral-rh", "G_subcentral-rh", "S_central-rh", "G_occipital_middle-lh", "G_occipital_middle-rh"};

        tAnnotSet.toLabels(tSurfSetInflated, lLabels, qListLabelRGBAs, lWantedLabels);

        //Get active source indices based on picked labels
        vDataIndices = sourceEstimateEvoked.indices_by_label(lLabels, bDoClust);

        //Generate node vertices based on picked labels
        MatrixX3f matNodePositions = t_clusteredFwd.getSourcePositionsByLabel(lLabels, tSurfSetInflated);
        pConnectivitySettingsManager->m_settings.setNodePositions(matNodePositions);*/
        pConnectivitySettingsManager->m_settings.setNodePositions(t_clusteredFwd, tSurfSetInflated);
    }

    pConnectivitySettingsManager->epochs = data;

    //Do connectivity estimation and visualize results
    pConnectivitySettingsManager->m_settings.setConnectivityMethods({sConnectivityMethod.toStdString()});
    pConnectivitySettingsManager->m_settings.setSamplingFrequency(raw.info.sfreq);
    pConnectivitySettingsManager->m_settings.setWindowType("hanning");

    ConnectivityData::IntermediateTrialData connectivityData;
    int iNumTrials = matDataList.size();
    for (int i = 0; i < iNumTrials; i++) {
        /*connectivityData.matData.resize(vDataIndices.rows(),matDataList.at(i).cols()-samplesToCutOut);

        for(int j = 0; j < vDataIndices.rows(); j++) {
            // Only calculate connectivity for post stim
            connectivityData.matData.row(j) = matDataList.at(i).row(vDataIndices(j)).segment(samplesToCutOut, matDataList.at(i).cols()-samplesToCutOut);
        }*/
        connectivityData.matData = matDataList.at(i).block(0,
                                                           samplesToCutOut,
                                                           matDataList.at(i).rows(),
                                                           matDataList.at(i).cols() - samplesToCutOut);

        pConnectivitySettingsManager->m_settings.append(connectivityData);
        pConnectivitySettingsManager->m_dataListOriginal.append(connectivityData);
    }

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        pConnectivitySettingsManager->onNumberTrialsChanged(iNumTrials);
        pConnectivitySettingsManager->onFreqBandChanged(7.0f, 13.0f);
        const bool written = !pConnectivitySettingsManager->m_networkData.empty() &&
            writeNetworkFigure(pConnectivitySettingsManager->m_networkData.front(), bDoSourceLoc ? &tSurfSetInflated : nullptr, iNumTrials);
        return written ? 0 : 1;
    }

    //Create NetworkView
    // The toolkit-free brain scene; --backend qt (default) or sdl chooses its window
    BrainSceneTree sceneTree;
    BrainSceneView brainView(queued_dispatcher(&a));
    BrainSceneTree* pModel = &sceneTree;
    BrainSceneView* pBrainView = &brainView;
    pBrainView->setTree(pModel);

    // The connectivity settings as a standalone panel
    auto pConnPanel = std::make_shared<ConnectivityPanel>();
    ConnectivityPanel::Callbacks connCallbacks;
    connCallbacks.metric_changed = [&pConnectivitySettingsManager](const std::string& metric) {
        pConnectivitySettingsManager->onConnectivityMetricChanged(QString::fromStdString(metric));
    };
    connCallbacks.number_trials_changed = [&pConnectivitySettingsManager, &pConnPanel, iNumTrials](int trials) {
        pConnPanel->set_number_trials(qMin(iNumTrials, trials));
        pConnectivitySettingsManager->onNumberTrialsChanged(qMin(iNumTrials, trials));
    };
    connCallbacks.frequency_band_changed = [&pConnectivitySettingsManager](float low, float high) {
        pConnectivitySettingsManager->onFreqBandChanged(low, high);
    };
    pConnPanel->set_callbacks(std::move(connCallbacks));
    // The panel draws in the same window as the brain scene and keeps its settings between runs
    QSettings settings(QStringLiteral("MNECPP"));
    QtSettingsStore store(settings);
    pConnPanel->load(store, "EX_CONNECTIVITY");
    PanelView connSettingsView(pConnPanel);

    QObject::connect(pConnectivitySettingsManager.data(), &ConnectivitySettingsManager::newConnectivityResultAvailable,
                     [&]([[maybe_unused]] const QString& a, const QString& b, const ConnectivityNetwork& c) {
                         pBrainView->loadNetwork(c, b.toStdString());
                         pBrainView->setNetworkThreshold(0.9);
                     });

    //Read and show sensor helmets
    if (!bDoSourceLoc && sChType.contains("meg", Qt::CaseInsensitive)) {
        //Read and show sensor helmets
        pBrainView->loadSensors((QCoreApplication::applicationDirPath() + "/../resources/general/sensorSurfaces/306m_rt.fif").toStdU16String());
    } else {
        // Add source estimate for source-level visualization
        int nVertLh = t_clusteredFwd.src[0].nuse;
        SourceEstimate stcLh, stcRh;
        stcLh.data = sourceEstimateEvoked.data.topRows(nVertLh);
        stcLh.vertices = sourceEstimateEvoked.vertices.head(nVertLh);
        stcLh.tmin = sourceEstimateEvoked.tmin;
        stcLh.tstep = sourceEstimateEvoked.tstep;
        stcLh.times = sourceEstimateEvoked.times;
        stcRh.data = sourceEstimateEvoked.data.bottomRows(sourceEstimateEvoked.data.rows() - nVertLh);
        stcRh.vertices = sourceEstimateEvoked.vertices.tail(sourceEstimateEvoked.vertices.size() - nVertLh);
        stcRh.tmin = sourceEstimateEvoked.tmin;
        stcRh.tstep = sourceEstimateEvoked.tstep;
        stcRh.times = sourceEstimateEvoked.times;
        // The vertno of a clustered source space holds label ids; the brain scene needs the centroid vertices
        if (t_clusteredFwd.isClustered()) {
            const std::vector<std::int32_t>& centroidsLh = t_clusteredFwd.src.hemisphereAt(0)->cluster_info.centroidVertno;
            const std::vector<std::int32_t>& centroidsRh = t_clusteredFwd.src.hemisphereAt(1)->cluster_info.centroidVertno;
            stcLh.vertices = Map<const VectorXi>(centroidsLh.data(), std::ssize(centroidsLh));
            stcRh.vertices = Map<const VectorXi>(centroidsRh.data(), std::ssize(centroidsRh));
        }

        QString tmpDir = QDir::tempPath();
        QString lhStcPath = tmpDir + "/mnecpp_connectivity-lh.stc";
        QString rhStcPath = tmpDir + "/mnecpp_connectivity-rh.stc";
        if (auto written = stcLh.write(lhStcPath.toStdU16String()); !written) {
            Log::warning("{}", written.error().what());
        }
        if (auto written = stcRh.write(rhStcPath.toStdU16String()); !written) {
            Log::warning("{}", written.error().what());
        }

        // Add hemisphere surfaces
        for (auto it = tSurfSetInflated.data().cbegin(); it != tSurfSetInflated.data().cend(); ++it) {
            int hIdx = it->first;
            QString hemi = (it->second.hemi() == 0) ? "lh" : "rh";
            QString surfType = QString::fromStdString(it->second.surf().empty() ? "inflated" : it->second.surf());
            pModel->addSurface("sample", hemi.toStdString(), surfType.toStdString(), it->second);
            if (tAnnotSet.size() > hIdx)
                pModel->addAnnotation("sample", hemi.toStdString(), tAnnotSet[hIdx]);
        }

        // Load source estimate and configure
        pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
            pBrainView->setSourceColormap("Jet");
            pBrainView->setSourceThresholds(0.0f, 0.5f, 10.0f);
        };
        pBrainView->loadSourceEstimate(lhStcPath.toStdU16String(), rhStcPath.toStdU16String());
    }

    pConnPanel->set_number_trials(iNumTrials);
    pConnectivitySettingsManager->onNumberTrialsChanged(iNumTrials);
    pConnectivitySettingsManager->onFreqBandChanged(static_cast<float>(pConnPanel->lower_frequency()), static_cast<float>(pConnPanel->upper_frequency()));

    const int result = show_tiles(parser.value(backendOption).toStdString().c_str(), {{"Brain", pBrainView}, {"Connectivity", &connSettingsView}}, "MNE-CPP connectivity");
    pConnPanel->save(store, "EX_CONNECTIVITY");
    return result;
}
