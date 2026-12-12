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
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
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
 * @param[in] network    The network.
 * @param[in] surfaces   The inflated surfaces the nodes lie on, or none for sensor-level networks.
 * @param[in] src        The source spaces of the nodes, or none for sensor-level networks.
 *
 * @return Where the figure puts the nodes, for the check against the expected anatomy: each on the vertex of its
 *         source, at its drawn position on the inflated surface, named by the label of its cluster.
 */
FigurePlacement nodePlacement(const ConnectivityNetwork& network, const FreeSurferSurfaceSet* surfaces, const SourceSpaces* src)
{
    FigurePlacement placement;
    placement.set_surface("inflated");
    if (!surfaces || !src) {
        return placement;
    }
    for (Eigen::Index k = 0; k < std::ssize(network.nodes()); ++k) {
        const auto located = src->locate(SourceIndex(static_cast<int>(k)));
        if (!located) {
            Log::warning("Cannot locate node {}: {}", k, located.error().what());
            continue;
        }
        // The nodes lie on the inflated surfaces moved by their offset, as the hemispheres are drawn
        const Eigen::Vector3f position = network.nodes()[static_cast<std::size_t>(k)].position() + (*surfaces)[located->hemi].offset();
        const std::string& name = located->name;
        placement.add("node").on_vertex(located->hemi, located->vertex).at(Position(position, network.frame())).with_name(name.substr(name.find(' ') + 1));
    }
    return placement;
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
    plot.set_colormap("viridis");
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
 * @param[in] src         The source spaces of the nodes, or none for sensor-level networks.
 *
 * @return Whether the figure was written.
 */
bool writeNetworkFigure(const ConnectivityNetwork& network, FreeSurferSurfaceSet* surfaces, int trials, const SourceSpaces* src)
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
    nodePlacement(network, surfaces, src).save(written);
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
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves

    CommandLineParser parser("Connectivity Example");
    parser.add_help_option();
    parser.add_option({{"annotType"}, "FreeSurferAnnotation <type> (for source level usage only).", "type", "aparc.a2009s"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.add_option({{"fwd"}, "Path to forwad solution <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"doSourceLoc"}, "Do source localization (for source level usage only).", "doSourceLoc", "true"});
    parser.add_option({{"doClust"}, "Do clustering of source space (for source level usage only).", "doClust", "true"});
    parser.add_option({{"cov"}, "Path to the covariance <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif"});
    parser.add_option({{"connectMethod"}, "Connectivity <method>, i.e., 'COR', 'XCOR.", "method", "IMAGCOH"});
    parser.add_option({{"sourceLocMethod"}, "Inverse estimation <method> (for source level usage only), i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM"});
    parser.add_option({{"snr"}, "The SNR <value> used for computation (for source level usage only).", "value", "3.0"});
    parser.add_option({{"aveIdx"}, "The average <index> to choose from the average file.", "index", "1"});
    parser.add_option({{"coilType"}, "The coil <type> (for sensor level usage only), i.e. 'grad' or 'mag'.", "type", "grad"});
    parser.add_option({{"chType"}, "The channel <type> (for sensor level usage only), i.e. 'eeg' or 'meg'.", "type", "meg"});
    parser.add_option({{"eve"}, "Path to the event <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif"});
    parser.add_option({{"fileIn"}, "The input file <in>.", "in", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"tmin"}, "The time minimum value for averaging in seconds relativ to the trigger onset.", "value", "-0.1"});
    parser.add_option({{"tmax"}, "The time maximum value for averaging in seconds relativ to the trigger onset.", "value", "0.4"});

    parser.add_option({{"backend"}, "Window of the brain scene: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_connectivity", MNE_CPP_VERSION);

    // Init from arguments
    std::string sConnectivityMethod = parser.value("connectMethod");
    std::string sAnnotType = parser.value("annotType");
    std::string sSubj = parser.value("subject");
    std::string sSubjDir = parser.value("subjectPath");
    std::string sFwd = parser.value("fwd");
    std::string sCov = parser.value("cov");
    std::string sSourceLocMethod = parser.value("sourceLocMethod");
    std::string sCoilType = parser.value("coilType");
    std::string sChType = parser.value("chType");
    std::string sEve = parser.value("eve");
    std::string sRaw = parser.value("fileIn");
    float fTMin = static_cast<float>(to_double(parser.value("tmin")).value_or(0.0));
    float fTMax = static_cast<float>(to_double(parser.value("tmax")).value_or(0.0));
    double dSnr = to_double(parser.value("snr")).value_or(0.0);
    int iEvent = to_int(parser.value("aveIdx")).value_or(0);

    bool bDoSourceLoc = false;
    bool bDoClust = false;
    if (parser.value("doSourceLoc") == "false" || parser.value("doSourceLoc") == "0") {
        bDoSourceLoc = false;
    } else if (parser.value("doSourceLoc") == "true" || parser.value("doSourceLoc") == "1") {
        bDoSourceLoc = true;
    }

    if (parser.value("doClust") == "false" || parser.value("doClust") == "0") {
        bDoClust = false;
    } else if (parser.value("doClust") == "true" || parser.value("doClust") == "1") {
        bDoClust = true;
    }

    //Set parameters
    std::vector<MatrixXd> matDataList;
    MatrixXi events;
    RowVectorXi picks;

    Forward t_clusteredFwd;
    Forward t_Fwd;

    FreeSurferSurfaceSet tSurfSetInflated(sSubj, 2, "inflated", path_from_utf8(sSubjDir));
    FreeSurferAnnotationSet tAnnotSet(sSubj, 2, sAnnotType, path_from_utf8(sSubjDir));


    bool keep_comp = false;
    fiff_int_t dest_comp = 0;

    // Create sensor level data
    Raw raw = read_raw_fif(sRaw).value();

    int samplesToCutOut = (abs(fTMin) + 0.0) * raw.info.sfreq;
    std::shared_ptr<ConnectivitySettingsManager> pConnectivitySettingsManager = std::make_shared<ConnectivitySettingsManager>();

    // Select bad channels
    //raw.info.bads << "MEG 2412" << "MEG 2413";

    // Setup compensators and projectors so they get applied while reading
    raw.activate_projections();
    if (!keep_comp)
        raw.apply_gradient_compensation(dest_comp).value();

    // Read the events
    events = read_events(path_from_utf8(sEve)).value().events;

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

    std::pair<float, float> pair(fTMin, 0.0f);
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

    const auto containsNoCase = [](const std::string& text, std::string_view part) {
        return to_lower(text).find(to_lower(part)) != std::string::npos;
    };
    if (!bDoSourceLoc) {
        // Pick relevant channels
        if (containsNoCase(sChType, "EEG")) {
            picks = raw.info.pick_types(false, true, false, {}, exclude);
        } else if (containsNoCase(sCoilType, "grad")) {
            // Only pick every second gradiometer which are not marked as bad.
            RowVectorXi picksTmp = raw.info.pick_types("grad", false, false, {}, exclude);
            picks.resize(0);

            for (int i = 0; i < picksTmp.cols() - 1; i += 2) {
                picks.conservativeResize(picks.cols() + 1);
                picks(picks.cols() - 1) = picksTmp(i);
            }
        } else if (containsNoCase(sCoilType, "mag")) {
            picks = raw.info.pick_types("mag", false, false, {}, exclude);
        }

        // Transform to a more generic data matrix list, pick only channels of interest and remove EOG channel
        MatrixXd matData;
        int iNumberRows = picks.cols(); //picks.cols() 32

        vDataIndices = VectorXi::LinSpaced(iNumberRows, 0, iNumberRows);

        for (int i = 0; i < std::ssize(data); ++i) {
            matData.resize(iNumberRows, data.at(i)->data.cols());

            for (int j = 0; j < iNumberRows; ++j) {
                matData.row(j) = data.at(i)->data.row(picks(j));
            }
            matDataList.push_back(matData);
        }

        // Generate network nodes
        if (const auto placed = pConnectivitySettingsManager->m_settings.setNodePositions(raw.info, picks); !placed) {
            Log::warning("The network nodes have no positions: {}", placed.error().what());
        }
    } else {
        //Create source level data
        t_Fwd = Forward(path_from_utf8(sFwd), {.surf_ori = true});

        // Load data
        SourceEstimate sourceEstimate;

        double lambda2 = 1.0 / pow(dSnr, 2);
        const std::string& method = sSourceLocMethod;

        // regularize noise covariance
        Covariance noise_cov = read_cov(sCov).value();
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
        MinimumNorm minimumNorm(inverse_operator, lambda2, method);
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
                matDataList.push_back(sourceEstimate.data);
            }
        }

        MinimumNorm minimumNormEvoked(inverse_operator, lambda2, method);
        sourceEstimateEvoked = minimumNormEvoked.calculateInverse(evoked, false);
        pConnectivitySettingsManager->m_matEvoked = evoked.data;
        pConnectivitySettingsManager->m_matEvokedSource = sourceEstimateEvoked.data;

        //Generate network nodes and define ROIs
        /*std::vector<Label> lLabels;
        std::vector<RowVector4i> qListLabelRGBAs;
        StringList lWantedLabels{"G_frontal_inf-Opercular_part-lh", "G_postcentral-lh", "G_precentral-lh", "G_subcentral-lh", "S_central-lh", "G_frontal_inf-Opercular_part-rh", "G_postcentral-rh", "G_precentral-rh", "G_subcentral-rh", "S_central-rh", "G_occipital_middle-lh", "G_occipital_middle-rh"};

        tAnnotSet.toLabels(tSurfSetInflated, lLabels, qListLabelRGBAs, lWantedLabels);

        //Get active source indices based on picked labels
        vDataIndices = index_values<VectorXi>(sourceEstimateEvoked.indices_by_label(lLabels));

        //Generate node vertices based on picked labels
        MatrixX3f matNodePositions = t_clusteredFwd.getSourcePositionsByLabel(lLabels, tSurfSetInflated);
        pConnectivitySettingsManager->m_settings.setNodePositions(PositionSet(matNodePositions, FIFFV_COORD_MRI));*/
        pConnectivitySettingsManager->m_settings.setNodePositions(t_clusteredFwd, tSurfSetInflated);
    }

    pConnectivitySettingsManager->epochs = data;

    //Do connectivity estimation and visualize results
    pConnectivitySettingsManager->m_settings.setConnectivityMethods({sConnectivityMethod});
    pConnectivitySettingsManager->m_settings.setSamplingFrequency(raw.info.sfreq);
    pConnectivitySettingsManager->m_settings.setWindowType("hanning");

    ConnectivityData::IntermediateTrialData connectivityData;
    const int iNumTrials = static_cast<int>(matDataList.size());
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
        pConnectivitySettingsManager->m_dataListOriginal.push_back(connectivityData);
    }

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        pConnectivitySettingsManager->onNumberTrialsChanged(iNumTrials);
        pConnectivitySettingsManager->onFreqBandChanged(7.0f, 13.0f);
        const bool written = !pConnectivitySettingsManager->m_networkData.empty() &&
            writeNetworkFigure(pConnectivitySettingsManager->m_networkData.front(), bDoSourceLoc ? &tSurfSetInflated : nullptr, iNumTrials,
                               bDoSourceLoc ? &t_clusteredFwd.src : nullptr);
        return written ? 0 : 1;
    }

    //Create NetworkView
    // The toolkit-free brain scene; --backend qt (default) or sdl chooses its window, whose event loop runs the tasks
    // the view hands over from its loading threads
    const std::unique_ptr<WorkbenchHost> host = make_window_host(parser.value("backend"), "MNE-CPP connectivity");
    if (!host) {
        return 1;
    }
    BrainSceneTree sceneTree;
    BrainSceneView brainView(host_dispatcher(*host));
    BrainSceneTree* pModel = &sceneTree;
    BrainSceneView* pBrainView = &brainView;
    pBrainView->setTree(pModel);

    // The connectivity settings as a standalone panel
    auto pConnPanel = std::make_shared<ConnectivityPanel>();
    ConnectivityPanel::Callbacks connCallbacks;
    connCallbacks.metric_changed = [&pConnectivitySettingsManager](const std::string& metric) {
        pConnectivitySettingsManager->onConnectivityMetricChanged(metric);
    };
    connCallbacks.number_trials_changed = [&pConnectivitySettingsManager, &pConnPanel, iNumTrials](int trials) {
        pConnPanel->set_number_trials(std::min(iNumTrials, trials));
        pConnectivitySettingsManager->onNumberTrialsChanged(std::min(iNumTrials, trials));
    };
    connCallbacks.frequency_band_changed = [&pConnectivitySettingsManager](float low, float high) {
        pConnectivitySettingsManager->onFreqBandChanged(low, high);
    };
    pConnPanel->set_callbacks(std::move(connCallbacks));
    //! [file_settings_store_usage]
    // The panel draws in the same window as the brain scene and keeps its settings between runs in a JSON file
    FileSettingsStore store(user_settings_dir() / "examples" / "ex_connectivity.json");
    pConnPanel->load(store, "EX_CONNECTIVITY");
    //! [file_settings_store_usage]
    PanelView connSettingsView(pConnPanel);

    pConnectivitySettingsManager->newConnectivityResultAvailable = [&](const std::string& /*sSubject*/, const std::string& b, const ConnectivityNetwork& c) {
        pBrainView->loadNetwork(c, b);
        pBrainView->setNetworkThreshold(0.9);
    };

    //Read and show sensor helmets
    if (!bDoSourceLoc && containsNoCase(sChType, "meg")) {
        //Read and show sensor helmets
        pBrainView->loadSensors(path_from_utf8(appDir + "/../resources/general/sensorSurfaces/306m_rt.fif"));
    } else {
        // Add source estimate for source-level visualization
        // Add hemisphere surfaces
        for (auto it = tSurfSetInflated.data().cbegin(); it != tSurfSetInflated.data().cend(); ++it) {
            int hIdx = it->first;
            std::string hemi = (it->second.hemi() == 0) ? "lh" : "rh";
            std::string surfType = it->second.surf().empty() ? "inflated" : it->second.surf();
            pModel->addSurface("sample", hemi, surfType, it->second);
            if (tAnnotSet.size() > hIdx)
                pModel->addAnnotation("sample", hemi, tAnnotSet[hIdx]);
        }

        // Load source estimate and configure
        pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
            pBrainView->setSourceColormap("jet");
            pBrainView->setSourceThresholds(0.0f, 0.5f, 10.0f);
        };
        // The view places each row on its vertex, those of a clustered estimate on the centroids of their clusters
        if (auto loaded = pBrainView->loadSourceEstimate(sourceEstimateEvoked, t_clusteredFwd.src); !loaded) {
            Log::critical("{}", loaded.error().what());
            return 1;
        }
    }

    pConnPanel->set_number_trials(iNumTrials);
    pConnectivitySettingsManager->onNumberTrialsChanged(iNumTrials);
    pConnectivitySettingsManager->onFreqBandChanged(static_cast<float>(pConnPanel->lower_frequency()), static_cast<float>(pConnPanel->upper_frequency()));

    TileWorkspace workspace;
    add_tiles(workspace, {{"Brain", pBrainView}, {"Connectivity", &connSettingsView}});
    const int result = run_window(*host, workspace);
    pConnPanel->save(store, "EX_CONNECTIVITY");
    store.save();
    return result;
}
