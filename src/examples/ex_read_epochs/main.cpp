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
 * @brief    Read stimulus-locked epochs from a raw FIFF recording with event selection and artifact rejection.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <math.h>
#include <mne/io/io.h>
#include <mne/mne/mne.h>
#include <mne/mne/mne_epoch_data_list.h>
#include <mne/viz/backends/qt/plots/helpers/figureexporter.h>
#include <mne/viz/backends/qt/plots/imagesc.h>
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_events_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <iostream>
#include <memory>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;
using namespace mne;
using namespace Eigen;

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

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Read Epochs Example");
    parser.addHelpOption();

    QCommandLineOption inputOption("fileIn", "The input file <in>.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption eventsFileOption("eve", "Path to the event <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif");
    QCommandLineOption evokedIdxOption("aveIdx", "The average <index> to choose from the average file.", "index", "3");
    QCommandLineOption pickAllOption("pickAll", "Pick all channels.", "pickAll", "false");
    QCommandLineOption keepCompOption("keepComp", "Keep compensators.", "keepComp", "false");
    QCommandLineOption destCompsOption("destComps", "<Destination> of the compensator which is to be calculated.", "destination", "0");

    parser.addOption(inputOption);
    parser.addOption(eventsFileOption);
    parser.addOption(evokedIdxOption);
    parser.addOption(pickAllOption);
    parser.addOption(keepCompOption);
    parser.addOption(destCompsOption);

    parser.process(a);

    //Load data
    QString t_fileRawName = parser.value(inputOption);

    qint32 event = parser.value(evokedIdxOption).toInt();
    QString t_sEventName = parser.value(eventsFileOption);
    float fTMin = -0.2f;
    float fTMax = 0.5f;

    bool keep_comp = false;
    if (parser.value(keepCompOption) == "false" || parser.value(keepCompOption) == "0") {
        keep_comp = false;
    } else if (parser.value(keepCompOption) == "true" || parser.value(keepCompOption) == "1") {
        keep_comp = true;
    }

    fiff_int_t dest_comp = parser.value(destCompsOption).toInt();

    bool pick_all = false;
    if (parser.value(pickAllOption) == "false" || parser.value(pickAllOption) == "0") {
        pick_all = false;
    } else if (parser.value(pickAllOption) == "true" || parser.value(pickAllOption) == "1") {
        pick_all = true;
    }

    // Setup for reading the raw data
    Raw raw = read_raw_fif(t_fileRawName.toStdString()).value();
    raw.activate_projections();
    if (!keep_comp)
        raw.apply_gradient_compensation(dest_comp).value();

    RowVectorXi picks;
    if (pick_all) {
        // Pick all
        picks.resize(raw.info.nchan);

        for (qint32 k = 0; k < raw.info.nchan; ++k) {
            picks(k) = k;
        }
    } else {
        StringList include{"STI 014"};
        bool want_meg = true;
        bool want_eeg = false;
        bool want_stim = false;

        picks = raw.info.pick_types(want_meg,
                                    want_eeg,
                                    want_stim,
                                    include,
                                    raw.info.bads);
    }

    // Read the events
    MatrixXi events;
    events = read_events(t_sEventName.toStdU16String()).value().events;

    // Read the epochs and reject epochs with EOG higher than 300e-06
    std::map<std::string, double> mapReject;
    mapReject.emplace("eog", 300e-06);

    MNEEpochDataList data = MNEEpochDataList::readEpochs(raw,
                                                         events,
                                                         fTMin,
                                                         fTMax,
                                                         event,
                                                         mapReject,
                                                         {},
                                                         picks);

    // Epochs image of the gradiometer with the largest average response, as mne.Epochs.plot_image draws it
    QList<std::shared_ptr<MNEEpochData>> kept;
    for (const std::shared_ptr<MNEEpochData>& epoch : data) {
        if (!epoch->isRejected()) {
            kept.append(epoch);
        }
    }
    Log::info("{}", QString("Read %1 epochs of event %2, %3 rejected.").arg(data.size()).arg(event).arg(data.size() - kept.size()).toStdString());
    if (kept.isEmpty()) {
        return 0;
    }
    const Index nSamples = kept.first()->epoch.cols();
    const double sfreq = raw.info.sfreq;
    int channel = -1;
    double strongest = -1.0;
    for (int c = 0; c < picks.size(); ++c) {
        if (raw.info.chs[picks(c)].unit != FIFF_UNIT_T_M) {
            continue;
        }
        RowVectorXd mean = RowVectorXd::Zero(nSamples);
        for (const std::shared_ptr<MNEEpochData>& epoch : kept) {
            mean += epoch->epoch.row(c) / kept.size();
        }
        if (mean.cwiseAbs().maxCoeff() > strongest) {
            strongest = mean.cwiseAbs().maxCoeff();
            channel = c;
        }
    }
    const int baselineEnd = static_cast<int>(-fTMin * sfreq);
    MatrixXd image(kept.size(), nSamples);
    for (int e = 0; e < kept.size(); ++e) {
        const RowVectorXd row = 1e13 * kept[e]->epoch.row(channel);
        image.row(e) = row.array() - row.head(baselineEnd).mean();
    }
    const double limit = image.cwiseAbs().maxCoeff() * 0.6;
    ImageSc epochsImage(image);
    epochsImage.setColorMap("RedBlue");
    epochsImage.setColorRange(-limit, limit);
    epochsImage.setTitle(QString("%1, %2 epochs [fT/cm]").arg(raw.info.ch_names[picks(channel)]).arg(kept.size()));
    epochsImage.setXLabel("Time [ms]");
    epochsImage.setYLabel("Epoch");
    epochsImage.setExtent(1000.0 * fTMin, 1000.0 * fTMax, kept.size(), 1.0);
    FigureExporter::save(epochsImage, "epochs_image", QString("Every epoch of event %1 in %2, baseline-corrected: the evoked response after the stimulus recurs from trial to trial under the noise.").arg(event).arg(raw.info.ch_names[picks(channel)]).toStdString());

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
