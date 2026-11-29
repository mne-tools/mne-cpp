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
 * @brief     Compute tangential gradient amplitudes from planar gradiometer data
 *
 * With MNE_CPP_FIGURE_DIR set, the amplitudes of the first condition at its peak are written as a topographic map.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#include <math.h>
#include <mne/base/log.h>
#include <mne/fiff/fiff.h>
#include <mne/mne/mne.h>
#include <mne/viz/brain/sensorfieldmapper.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/topo_map_figure.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <iostream>
#include <numbers>
#include <string>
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

//=============================================================================================================
/**
 * Writes the tangential gradient amplitudes of the first condition at its peak after the stimulus as a
 * topographic map, on the 2-D sensor positions mne.viz.plot_topomap uses for Vectorview gradiometers: the
 * position of the first gradiometer of each pair, projected azimuthally around the head sphere fitted to the
 * head shape points, moved into device coordinates with z = 0.
 *
 * @param[in] set     The evoked data sets; row pairs(p, 0) of the first holds the squared amplitude of pair p.
 * @param[in] pairs   The gradiometer pairs by row.
 * @param[in] npair   Number of pairs.
 */
void write_grad_amp_figure(const FiffEvokedSet& set, const MatrixXi& pairs, int npair)
{
    const FiffInfo& info = set.info;
    const FiffEvoked& evoked = set.evoked.front();
    std::vector<int> good;
    good.reserve(static_cast<std::size_t>(npair));
    for (int p = 0; p < npair; ++p) {
        if (!std::ranges::contains(info.bads, info.ch_names[static_cast<std::size_t>(pairs(p, 0))]) && !std::ranges::contains(info.bads, info.ch_names[static_cast<std::size_t>(pairs(p, 1))])) {
            good.push_back(p);
        }
    }

    // The peak: the largest amplitude of any good pair after the stimulus
    Index peak = 0;
    double peakValue = -1.0;
    for (Index t = 0; t < evoked.data.cols(); ++t) {
        for (const int p : good) {
            if (evoked.times(t) > 0.0f && evoked.data(pairs(p, 0), t) > peakValue) {
                peakValue = evoked.data(pairs(p, 0), t);
                peak = t;
            }
        }
    }

    float radius = 0.0f;
    const Vector3f originHead = viz::SensorFieldMapper::fitSphereOrigin(info, &radius);
    float origin[3] = {originHead.x(), originHead.y(), originHead.z()};
    mne::Transform::apply_trans(origin, info.dev_head_t.inverted(), true);
    const Vector3d center(origin[0], origin[1], 0.0);

    std::vector<viz::SensorLayout::Sensor> sensors;
    std::vector<double> values;
    sensors.reserve(good.size());
    values.reserve(good.size());
    for (const int p : good) {
        const Vector3d r = info.chs[static_cast<std::size_t>(pairs(p, 0))].chpos.r0.cast<double>() - center;
        const double polar = std::acos(r.z() / r.norm());
        const double azimuth = std::atan2(r.y(), r.x());
        const double distance = polar * r.norm() / (std::numbers::pi / 2.0);
        std::string name = info.ch_names[static_cast<std::size_t>(pairs(p, 0))];
        name.back() = 'x';
        sensors.push_back({name, {center.x() + distance * std::cos(azimuth), center.y() + distance * std::sin(azimuth)}});
        values.push_back(std::sqrt(evoked.data(pairs(p, 0), peak)) * 1e13); // T/m -> fT/cm
    }

    const auto strongest = static_cast<std::size_t>(std::ranges::max_element(values) - values.begin());
    const std::string strongestName = sensors[strongest].name;
    const double strongestValue = values[strongest];
    const char* side = sensors[strongest].position.x > center.x() ? "right" : "left";

    viz::TopoMapFigure map;
    viz::TopoInterpolatorOptions options;
    options.extrapolation = viz::TopoExtrapolation::Local; // MNE's extrapolate="local", as for MEG
    map.set_options(options);
    map.set_sensors(std::move(sensors));
    map.set_head({center.x(), center.y()}, radius);
    map.set_values(std::move(values));
    map.set_norm(true);
    map.set_resolution(128);
    map.set_colormap("Viridis");
    map.set_colorbar_label("fT/cm");
    map.set_title(std::format("{}: tangential gradient amplitude at {:.0f} ms", evoked.comment, 1000.0 * evoked.times(peak)));
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(map.picture(800, 640, metrics, viz::Font{"", 0.0, 13.0}), "grad_amp",
                            std::format("Tangential gradient amplitude sqrt(b1^2 + b2^2) of the {} good gradiometer pairs in the '{}' response "
                                        "{:.0f} ms after the stimulus, when it peaks: {:.0f} fT/cm at {} over the {} hemisphere.",
                                        good.size(), evoked.comment, 1000.0 * evoked.times(peak), strongestValue, strongestName, side));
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
    QCoreApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Evoked Grad Amp Example");
    parser.addHelpOption();

    QCommandLineOption evokedFileOption("ave", "Path to the evoked/average <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif");
    QCommandLineOption doBaselineption("doBaseline", "Do baseline correction.", "doBaseline", "false");

    parser.addOption(evokedFileOption);
    parser.addOption(doBaselineption);

    parser.process(a);

    //generate FiffEvokedSet
    FiffEvokedSet p_FiffEvokedSet(parser.value(evokedFileOption).toStdU16String());

    //mne_ex_evoked_grad_amp.m example
    fiff_int_t coil1, coil2;
    QString one, two;
    QChar lastone, lasttwo;
    qint32 npair = 0;
    MatrixXi pairs(p_FiffEvokedSet.info.nchan, 2);
    fiff_double_t base1, base2;

    StringList ch_sel_names;

    //settings
    bool do_baseline = false;
    if (parser.value(doBaselineption) == "false" || parser.value(doBaselineption) == "0") {
        do_baseline = false;
    } else if (parser.value(doBaselineption) == "true" || parser.value(doBaselineption) == "1") {
        do_baseline = true;
    }

    fiff_int_t b1 = 1;
    fiff_int_t b2 = 1;
    fiff_double_t bmin = 0;
    fiff_double_t bmax = 0.231;

    for (qint32 i = 0; i < p_FiffEvokedSet.info.nchan - 1; ++i) {
        //First check the coil types
        coil1 = p_FiffEvokedSet.info.chs.at(i).chpos.coil_type;
        coil2 = p_FiffEvokedSet.info.chs.at(i + 1).chpos.coil_type;
        if (coil1 == coil2 && (coil1 == 2 || coil1 == 3012 || coil1 == 3013)) {
            one = QString::fromStdString(p_FiffEvokedSet.info.ch_names[i]);
            two = QString::fromStdString(p_FiffEvokedSet.info.ch_names[i + 1]);
            lastone = one.at(one.size() - 1);
            lasttwo = one.at(two.size() - 1);

            //Then the channel names
            if ((one.left(3) == "MEG") && (two.left(3) == "MEG") && (one.left(one.size() - 1) == two.left(two.size() - 1)) && ((one.right(1) == "2" && two.right(1) == "3") || (one.right(1) == "3" && two.right(1) == "2"))) {
                pairs(npair, 0) = (int)i;
                pairs(npair, 1) = i + 1;
                ++npair;
                ++i;
            }
        }
    }

    printf("\nComputing the amplitudes");
    if (do_baseline) {
        printf("(Baseline = %7.1f ... %7.1f ms)',1000*bmin,1000*bmax)", 1000 * bmin, 1000 * bmax);
    }
    printf("...");

    for (qint32 i = 0; i < std::ssize(p_FiffEvokedSet.evoked) - 1; ++i) {
        if (b2 > b1) {
            b1 = (p_FiffEvokedSet.info.sfreq * bmin) - p_FiffEvokedSet.evoked[i].first;
            b2 = (p_FiffEvokedSet.info.sfreq * bmax) - p_FiffEvokedSet.evoked[i].last;
            if (b1 < 1)
                b1 = 1;
            if (b2 > p_FiffEvokedSet.evoked[i].data.cols())
                b2 = p_FiffEvokedSet.evoked[i].data.cols();
        } else {
            b1 = 1;
            b2 = 1;
        }

        //go through all pairs
        qint16 p0, p1;
        ArrayXd tmparray;

        for (qint32 p = 0; p < npair; ++p) {
            p0 = pairs(p, 0);
            p1 = pairs(p, 1);

            if (b2 > b1) {
                Matrix<double, 1, Dynamic> tmpbase1;
                Matrix<double, 1, Dynamic> tmpbase2;

                tmpbase1 = p_FiffEvokedSet.evoked[i].data.block(pairs(p, 0), (b2 - b1), 1, p_FiffEvokedSet.evoked[i].data.cols());
                base1 = tmpbase1.sum() / tmpbase1.rows();
                tmpbase2 = p_FiffEvokedSet.evoked[i].data.block(pairs(p, 1), (b2 - b1), 1, p_FiffEvokedSet.evoked[i].data.cols());
                base2 = tmpbase2.sum() / tmpbase2.rows();

                tmparray = ((p_FiffEvokedSet.evoked[i].data.row(p0).array() - base1).square()) + ((p_FiffEvokedSet.evoked[i].data.row(p1).array() - base2).square()).square();
                p_FiffEvokedSet.evoked[i].data.row(p0) = tmparray.matrix();
            } else {
                tmparray = ((p_FiffEvokedSet.evoked[i].data.row(p0).array()).square()) + ((p_FiffEvokedSet.evoked[i].data.row(p1).array()).square());
                p_FiffEvokedSet.evoked[i].data.row(p0) = tmparray.matrix();
            }
        }
        printf(".");
    }
    printf("[done]\n");

    // The loop above leaves out the last data set, so the first holds amplitudes only if there are several
    if (p_FiffEvokedSet.evoked.size() > 1) {
        write_grad_amp_figure(p_FiffEvokedSet, pairs, npair);
    }

    //Compose the selection name list
    for (qint32 i = 0; i < npair; ++i) {
        ch_sel_names.push_back(p_FiffEvokedSet.info.ch_names.at(i));
    }

    //Omit MEG channels but include others
    for (qint32 p = 0; p < p_FiffEvokedSet.info.nchan; ++p) {
        if ((p_FiffEvokedSet.info.channel_type(p) == "grad") || (p_FiffEvokedSet.info.channel_type(p) == "mag")) {
            ch_sel_names.push_back(p_FiffEvokedSet.info.ch_names.at(p));
        }
    }

    //Modify the bad channel list
    if (!p_FiffEvokedSet.info.bads.empty()) {
        QString firstOfPair, secondOfPair;

        for (qint32 i = 0; i < npair; ++i) {
            firstOfPair = QString::fromStdString(p_FiffEvokedSet.info.ch_names.at(pairs(i, 0)));
            secondOfPair = QString::fromStdString(p_FiffEvokedSet.info.ch_names.at(pairs(i, 1)));

            //If one channel of the planar gradiometer is marked bad, add the other to the bad channel list
            if (!std::ranges::contains(p_FiffEvokedSet.info.bads, firstOfPair.toStdString()) && std::ranges::contains(p_FiffEvokedSet.info.bads, secondOfPair.toStdString()))
                p_FiffEvokedSet.info.bads.push_back(secondOfPair.toStdString());
            if (std::ranges::contains(p_FiffEvokedSet.info.bads, firstOfPair.toStdString()) && !std::ranges::contains(p_FiffEvokedSet.info.bads, secondOfPair.toStdString()))
                p_FiffEvokedSet.info.bads.push_back(firstOfPair.toStdString());
        }
    }

    //Do the picking
    p_FiffEvokedSet.pick_channels(ch_sel_names);

    //Optionally write an output file
    //ToDo: implement MNE root function fiff_write_evoked

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
