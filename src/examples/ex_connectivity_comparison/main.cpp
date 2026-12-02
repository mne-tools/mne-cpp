//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           johaenns <j.vorw01@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2016
 * @brief     Compare connectivity metrics side by side on the same averaged sensor- or source-level data.
 *
 * With MNE_CPP_FIGURE_DIR set, the network and the connectivity matrix of every metric are rendered (the networks on
 * the CPU with BrainSnapshot) and written as figures, and the example exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/3d/view/brainview.h>
#include <mne/base/string_utils.h>
#include <mne/viz/backends/qt/3d/model/braintreemodel.h>
#include <mne/viz/backends/qt/3d/model/items/networktreeitem.h>
#include <mne/connectivity/compute_connectivity.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/connectivity/metrics/connectivity_metric.h>
#include <mne/core/raw.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fs/freesurfer_surface_set.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/core/epochs.h>
#include <mne/fwd/fwd_solution.h>
#include <mne/inv/inv_cortical_map.h>
#include <mne/inv/inv_mne_data.h>
#include <mne/inv/inv_operator.h>
#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/base/log.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/panels/connectivity_panel.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/networkobject.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/image_plot.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_cov_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QMainWindow>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QObject>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <map>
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
    snapshot.view().brainShader = Holographic;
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
 * Writes the networks of all metrics from above and their connectivity matrices, each as a grid of three columns.
 *
 * @param[in] networks    The networks, normalized.
 * @param[in] surfaces    The inflated surfaces the nodes lie on, or none for sensor-level networks.
 * @param[in] trials      Number of trials they were computed from.
 *
 * @return Whether the figures were written.
 */
bool writeComparisonFigures(const std::vector<ConnectivityNetwork>& networks, FreeSurferSurfaceSet* surfaces, int trials)
{
    if (networks.empty()) {
        return false;
    }
    constexpr double kThreshold = 0.9;
    constexpr int kColumns = 3;
    constexpr double kSize = 300.0;
    constexpr double kTitle = 26.0;
    const int rows = (static_cast<int>(networks.size()) + kColumns - 1) / kColumns;
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    const auto [lower, upper] = networks.front().frequency_range();

    Canvas canvas(kColumns * kSize, rows * (kTitle + kSize), Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    DisplayList matrices{kColumns * kSize, rows * kSize, Color::white(), {}};
    for (std::size_t i = 0; i < networks.size(); ++i) {
        const std::size_t column = i % kColumns;
        const std::size_t rowIndex = i / kColumns;
        const double left = static_cast<double>(column) * kSize;
        const double row = static_cast<double>(rowIndex);
        const double top = row * (kTitle + kSize);
        const ConnectivityNetwork& network = networks[i];
        canvas.draw_image(Rect{left, top + kTitle, kSize, kSize}, renderNetwork(network, surfaces, kThreshold, static_cast<int>(kSize), static_cast<int>(kSize)), true);
        canvas.set_pen(Color{51, 51, 51});
        canvas.draw_text(Rect{left, top, kSize, kTitle}, Align::HCenter | Align::VCenter,
                         std::format("{}: edges >= {:g}: {}", network.method(), kThreshold, (network.connectivity_matrix(EdgeSet::full, false).array() >= kThreshold).count()));
        place(matrices, matrixPlot(network, network.method()).render(kSize, kSize, metrics, font), left, row * kSize);
    }
    const std::string nodes = std::format("{} {} nodes", networks.front().nodes().size(), surfaces ? "source" : "sensor");
    const bool written = !FigureWriter::save(canvas.take(), "networks",
                                             std::format("The {} metrics on the same {} trials of {}, averaged over {:g} to {:g} Hz and normalized, from above: "
                                                         "the edges with weights of at least {:g}.",
                                                         networks.size(), trials, nodes, lower, upper, kThreshold))
                              .empty();
    return !FigureWriter::save(matrices, "matrices",
                               std::format("Connectivity matrices of the {} metrics over the {}, {:g} to {:g} Hz, normalized to 0 to 1.", networks.size(),
                                           nodes, lower, upper))
                .empty() &&
        written;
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


    QCommandLineParser parser;
    parser.setApplicationDescription("Connectivity Comparison Example");
    parser.addHelpOption();

    QCommandLineOption annotOption("annotType", "FreeSurferAnnotation <type> (for source level usage only).", "type", "aparc.a2009s");
    QCommandLineOption sourceLocOption("doSourceLoc", "Do source localization (for source level usage only).", "doSourceLoc", "true");
    QCommandLineOption clustOption("doClust", "Do clustering of source space (for source level usage only).", "doClust", "true");
    QCommandLineOption sourceLocMethodOption("sourceLocMethod", "Inverse estimation <method> (for source level usage only), i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM");
    QCommandLineOption snrOption("snr", "The SNR <value> used for computation (for source level usage only).", "value", "1.0");
    QCommandLineOption evokedIndexOption("aveIdx", "The average <index> to choose from the average file.", "index", "3");
    QCommandLineOption coilTypeOption("coilType", "The coil <type> (for sensor level usage only), i.e. 'grad' or 'mag'.", "type", "grad");
    QCommandLineOption chTypeOption("chType", "The channel <type> (for sensor level usage only), i.e. 'eeg' or 'meg'.", "type", "meg");
    QCommandLineOption tMinOption("tmin", "The time minimum value for averaging in seconds relativ to the trigger onset.", "value", "-0.1");
    QCommandLineOption tMaxOption("tmax", "The time maximum value for averaging in seconds relativ to the trigger onset.", "value", "0.4");
    QCommandLineOption eventsFileOption("eve", "Path to the event <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif");
    QCommandLineOption rawFileOption("fileIn", "Path to the raw <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption subjectOption("subj", "Selected <subject> (for source level usage only).", "subject", "sample");
    QCommandLineOption subjectPathOption("subjDir", "Selected <subjectPath> (for source level usage only).", "subjectPath", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects");
    QCommandLineOption fwdOption("fwd", "Path to forwad solution <file> (for source level usage only).", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif");
    QCommandLineOption covFileOption("cov", "Path to the covariance <file> (for source level usage only).", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif");
    QCommandLineOption trialOption("ntrials", "The number of averaged trials.", "value", "200");
    QCommandLineOption freqMinOption("freqmin", "The lower frequency bound for connectivity computation.", "value", "7.0");
    QCommandLineOption freqMaxOption("freqmax", "The upper frequency bound for connectivity computation.", "value", "13.0");
    parser.addOption(annotOption);
    parser.addOption(subjectOption);
    parser.addOption(subjectPathOption);
    parser.addOption(fwdOption);
    parser.addOption(sourceLocOption);
    parser.addOption(clustOption);
    parser.addOption(covFileOption);
    parser.addOption(sourceLocMethodOption);
    parser.addOption(snrOption);
    parser.addOption(evokedIndexOption);
    parser.addOption(coilTypeOption);
    parser.addOption(chTypeOption);
    parser.addOption(eventsFileOption);
    parser.addOption(rawFileOption);
    parser.addOption(tMinOption);
    parser.addOption(tMaxOption);
    parser.addOption(trialOption);
    parser.addOption(freqMinOption);
    parser.addOption(freqMaxOption);

    parser.process(a);

    // Init from arguments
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
    int iNumTrials = parser.value(trialOption).toInt();
    double dFreqMin = parser.value(freqMinOption).toDouble();
    double dFreqMax = parser.value(freqMaxOption).toDouble();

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

    FwdSolution t_clusteredFwd;
    FwdSolution t_Fwd;

    FreeSurferSurfaceSet tSurfSetInflated(sSubj.toStdString(), 2, "inflated", sSubjDir.toStdU16String());
    FreeSurferAnnotationSet tAnnotSet(sSubj.toStdString(), 2, sAnnotType.toStdString(), sSubjDir.toStdU16String());

    Covariance noise_cov = read_cov(sCov.toStdString()).value();

    bool keep_comp = false;
    fiff_int_t dest_comp = 0;

    ConnectivityData conSettings;

    // Create sensor level data
    Raw raw = read_raw_fif(sRaw.toStdString()).value();

    // Select bad channels
    //raw.info.bads << "MEG 2412" << "MEG 2413";

    // Setup compensators and projectors so they get applied while reading
    raw.activate_projections();
    if (!keep_comp)
        raw.apply_gradient_compensation(dest_comp).value();

    // Read the events
    events = read_events(sEve.toStdU16String()).value().events;

    // Read the epochs and reject bad epochs. Note, that SSPs are automatically applied to the data if activate_projections() was called beforehand.
    std::map<std::string, double> mapReject;
    mapReject.emplace("eog", 100e-06);
    mapReject.emplace("grad", 3000e-13);
    mapReject.emplace("mag", 3.5e-12);

    Epochs data = Epochs::readEpochs(raw,
                                     events,
                                     fTMin,
                                     fTMax,
                                     iEvent,
                                     mapReject);
    data.dropRejected();
    QPair<float, float> pair(fTMin, 0.0f);
    data.applyBaselineCorrection(pair);

    Evoked evoked = data.average(raw.info,
                                 fTMin,
                                 fTMax);
    InvSourceEstimate sourceEstimateEvoked;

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
            RowVectorXi picksTmp = raw.info.pick_types("grad", false, false);
            picks.resize(0);

            for (int i = 0; i < picksTmp.cols() - 1; i += 2) {
                if (!std::ranges::contains(raw.info.bads, raw.info.ch_names.at(picksTmp(i)))) {
                    picks.conservativeResize(picks.cols() + 1);
                    picks(picks.cols() - 1) = picksTmp(i);
                }
            }
        } else if (sCoilType.contains("mag", Qt::CaseInsensitive)) {
            picks = raw.info.pick_types("mag", false, false, {}, exclude);
        }

        // Generate network nodes
        conSettings.setNodePositions(raw.info, picks);

        // Transform to a more generic data matrix list, pick only channels of interest and remove EOG channel
        MatrixXd matData;
        int iNumberRows = picks.cols(); //picks.cols() 32

        for (int i = 0; i < std::ssize(data); ++i) {
            matData.resize(iNumberRows, data.at(i)->data.cols());

            for (qint32 j = 0; j < iNumberRows; ++j) {
                matData.row(j) = data.at(i)->data.row(picks(j));
            }
            matDataList << matData;
        }
    } else {
        //Create source level data
        t_Fwd = FwdSolution(sFwd.toStdU16String(), {.surf_ori = true});

        // Load data
        InvSourceEstimate sourceEstimate;

        double lambda2 = 1.0 / pow(dSnr, 2);
        QString method(sSourceLocMethod);

        // regularize noise covariance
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

        InvOperator inverse_operator(raw.info,
                                     t_clusteredFwd,
                                     noise_cov,
                                     0.2f,
                                     0.8f);

        // Compute inverse solution
        InvMinimumNorm minimumNorm(inverse_operator, lambda2, method.toStdString());
        minimumNorm.doInverseSetup(1, true);

        picks = raw.info.pick_types("all", true, false, {}, exclude);
        data.pick_channels(picks);
        for (int i = 0; i < std::ssize(data); i++) {
            sourceEstimate = minimumNorm.calculateInverse(data.at(i)->data,
                                                          0.0f,
                                                          1.0 / raw.info.sfreq,
                                                          true);

            if (sourceEstimate.empty()) {
                printf("Source estimate is empty");
            } else {
                matDataList << sourceEstimate.data;
            }
        }

        InvMinimumNorm minimumNormEvoked(inverse_operator, lambda2, method.toStdString());
        sourceEstimateEvoked = minimumNormEvoked.calculateInverse(evoked, false);

        // Generate network nodes
        conSettings.setNodePositions(t_clusteredFwd, tSurfSetInflated);
    }

    // Compute the connectivity estimates for the methods to be compared
    conSettings.setConnectivityMethods({"COH", "COR", "XCOR", "PLI", "IMAGCOH", "PLV", "WPLI", "USPLI", "DSWPLI"});

    iNumTrials = qMin(iNumTrials, matDataList.size());
    for (int i = 0; i < iNumTrials; i++) {
        // Only calculate connectivity for post stim
        int samplesToCutOut = abs(fTMin * raw.info.sfreq);
        conSettings.append(matDataList.at(i).block(0,
                                                   samplesToCutOut,
                                                   matDataList.at(i).rows(),
                                                   matDataList.at(i).cols() - samplesToCutOut));
    }

    conSettings.setSamplingFrequency(raw.info.sfreq);
    conSettings.setWindowType("hanning");
    // The spectral metrics need only the bins up to the upper band edge; the whole spectrum of every metric would
    // take gigabytes for a few hundred source nodes
    const int halfSpectrum = conSettings.getFFTSize() / 2 + 1;
    const double binsPerHz = (halfSpectrum - 1) / (raw.info.sfreq / 2.0);
    conSettings.set_frequency_bins(0, std::min(halfSpectrum, static_cast<int>(std::floor(dFreqMax * binsPerHz)) + 2));

    std::vector<ConnectivityNetwork> lNetworks = compute_connectivity(conSettings);

    std::map<std::string, Vector4i> mColor;
    mColor["COR"] = Vector4i(90, 26, 100, 255);
    mColor["XCOR"] = Vector4i(255, 20, 80, 255);
    mColor["PLI"] = Vector4i(255, 255, 0, 255);
    mColor["COH"] = Vector4i(2, 89, 100, 255);
    mColor["IMAGCOH"] = Vector4i(50, 255, 48, 255);
    mColor["PLV"] = Vector4i(0, 255, 255, 255);
    mColor["WPLI"] = Vector4i(255, 0, 100, 255);
    mColor["USPLI"] = Vector4i(255, 89, 200, 255);
    mColor["DSWPLI"] = Vector4i(25, 10, 255, 255);

    for (int j = 0; j < std::ssize(lNetworks); ++j) {
        lNetworks[j].set_frequency_range(dFreqMin, dFreqMax);
        lNetworks[j].normalize();
        NetworkStyle visInfo = lNetworks[j].visualization_info();
        visInfo.coloring = NetworkStyle::Coloring::fixed;
        visInfo.node_color = mColor[lNetworks[j].method()];
        visInfo.edge_color = visInfo.node_color;
        lNetworks[j].set_visualization_info(std::move(visInfo));
    }

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        return writeComparisonFigures(lNetworks, bDoSourceLoc ? &tSurfSetInflated : nullptr, iNumTrials) ? 0 : 1;
    }

    // Create BrainView for visualization
    BrainView* pBrainView = new BrainView();
    BrainTreeModel* pModel = new BrainTreeModel();
    pBrainView->setModel(pModel);

    // Load all networks
    for (int j = 0; j < std::ssize(lNetworks); ++j) {
        pBrainView->loadNetwork(lNetworks[j], QString::fromStdString(lNetworks[j].method()));
    }
    pBrainView->setNetworkThreshold(0.9);

    // Create ConnectivitySettingsView as standalone widget
    auto pConnPanel = std::make_shared<ConnectivityPanel>();
    auto pConnSettingsView = std::make_unique<PanelWidget>(pConnPanel, QStringLiteral("EX_CONNECTIVITY_COMP"));
    pConnPanel->set_number_trials(iNumTrials);
    pConnPanel->set_frequency_band(dFreqMin, dFreqMax);

    //Read and show sensor helmets
    if (!bDoSourceLoc && sChType.contains("meg", Qt::CaseInsensitive)) {
        pBrainView->loadSensors((QCoreApplication::applicationDirPath() + "/../resources/general/sensorSurfaces/306m_rt.fif").toStdU16String());
    } else {
        // Add source estimate for source-level visualization
        int nVertLh = t_clusteredFwd.src[0].nuse;
        InvSourceEstimate stcLh, stcRh;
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

        QString tmpDir = QDir::tempPath();
        QString lhStcPath = tmpDir + "/mnecpp_connectivity_comparison-lh.stc";
        QString rhStcPath = tmpDir + "/mnecpp_connectivity_comparison-rh.stc";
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
            pModel->addSurface("sample", hemi, surfType, it->second);
            if (tAnnotSet.size() > hIdx)
                pModel->addAnnotation("sample", hemi, tAnnotSet[hIdx]);
        }

        // Load source estimate and configure
        QObject::connect(pBrainView, &BrainView::sourceEstimateLoaded, [&](int /*nTimePoints*/) {
            pBrainView->setSourceColormap("Jet");
            pBrainView->setSourceThresholds(0.0f, 0.5f, 10.0f);
        });
        pBrainView->loadSourceEstimate(lhStcPath.toStdU16String(), rhStcPath.toStdU16String());
    }

    // The comparison uses fixed trials and band, so changes are reverted
    ConnectivityPanel::Callbacks connCallbacks;
    connCallbacks.number_trials_changed = [&pConnPanel, iNumTrials]([[maybe_unused]] int trials) {
        pConnPanel->set_number_trials(iNumTrials);
    };
    connCallbacks.frequency_band_changed = [&pConnPanel, dFreqMin, dFreqMax](float, float) {
        pConnPanel->set_frequency_band(dFreqMin, dFreqMax);
    };
    pConnPanel->set_callbacks(std::move(connCallbacks));

    pConnSettingsView->show();
    pBrainView->show();

    return a.exec();
}
