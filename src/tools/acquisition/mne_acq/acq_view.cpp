//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    mne_acq view: live traces of a source in a sweep display (viz::TraceBrowserClient in a qt::SurfaceView).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_view.h"

#include <mne/acq/acq_eigen.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/viz/backends/qt/kit/surfaceview.h>
#include <mne/viz/backends/qt/viewers/helpers/channeldatamodel.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/trace_browser_client.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QImage>
#include <QTimer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <print>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/** Draws the whole browser, traces, labels, ruler and bars, on the CPU; works without a GPU or a display. */
QImage renderWindow(TraceBrowserClient& browser, const QSize& size)
{
    SurfaceSize surface;
    surface.width = size.width();
    surface.height = size.height();
    surface.pixel_width = size.width();
    surface.pixel_height = size.height();
    browser.resize(surface);
    GpuFrameTarget target;
    target.pixel_width = size.width();
    target.pixel_height = size.height();
    SoftwareRenderer renderer;
    const Image image = renderer.render(browser.frame(target), browser.resources());
    return QImage(image.rgba.data(), image.width, image.height, image.width * 4, QImage::Format_RGBA8888).copy();
}

} // namespace

int runAcqView(int& argc, char** argv, AcqDevice& device, double window, double duration, const std::string& screenshot)
{
    const QApplication app(argc, argv);
    auto reader = device.stream().reader(AcqReader::ReadMode::Lossless);
    if (!reader) {
        std::print(stderr, "mne_acq: {}\n", reader.error().text());
        return 2;
    }
    const auto streamInfo = reader->stream().info();
    auto fiffInfo = toFiffInfo(*streamInfo);
    if (!fiffInfo) {
        std::print(stderr, "mne_acq: {}\n", fiffInfo.error().text());
        return 2;
    }
    const auto channels = static_cast<Eigen::Index>(streamInfo->channels.size());
    // Sweep display: a fixed window that the newest samples overwrite from left to right, so traces stand still.
    const auto width = std::max<Eigen::Index>(2, static_cast<Eigen::Index>(std::lround(window * streamInfo->sfreq)));

    ChannelDataModel model;
    TraceBrowserClient browser;
    browser.set_source(&model.buffer());
    SurfaceView view;
    QObject::connect(&model, &ChannelDataModel::dataChanged, &view, [&browser] { browser.data_changed(); });
    QObject::connect(&model, &ChannelDataModel::metaChanged, &view, [&browser] { browser.data_changed(); });
    TraceBrowserClient::Callbacks callbacks;
    callbacks.channel_bad_toggled = [&model](int channel, bool bad) {
        model.setChannelBad(channel, bad);
    };
    callbacks.detrend_cycle_requested = [&model] {
        // None, mean, linear, none: the cycle of the key D
        const DetrendMode mode = model.detrendMode();
        model.setDetrendMode(mode == DetrendMode::None ? DetrendMode::Mean : mode == DetrendMode::Mean ? DetrendMode::Linear
                                                                                                       : DetrendMode::None);
    };
    browser.set_callbacks(std::move(callbacks));
    view.setWindowTitle(QStringLiteral("mne_acq view %1").arg(QString::fromStdString(device.description().uri)));
    view.resize(1200, 700);
    model.init(std::make_shared<mne::FiffInfo>(*fiffInfo));
    browser.set_sfreq(fiffInfo->sfreq);
    browser.set_overview_visible(false);
    browser.set_window_seconds(window);
    Eigen::MatrixXd sweep = Eigen::MatrixXd::Zero(channels, width);
    browser.set_file_bounds(0, static_cast<int>(width) - 1);
    model.setData(sweep, 0);
    browser.scroll_to_sample(0, false);
    view.setClient(&browser);
    view.show();

    if (const AcqError started = device.start(); !started.ok()) {
        std::print(stderr, "mne_acq: {}\n", started.text());
        return 2;
    }

    std::vector<AcqEvent> events;
    Eigen::MatrixXd block;
    std::uint64_t next = 0;
    bool ended = false;
    bool shotSaved = true;
    const auto startTime = std::chrono::steady_clock::now();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        bool added = false;
        for (;;) {
            auto acquired = reader->acquire(0, 0ms);
            if (!acquired) {
                const AcqErrorCode code = acquired.error().code();
                ended = code == AcqErrorCode::EndOfStream || code == AcqErrorCode::DeviceStopped;
                break;
            }
            AcqBlockView& acquiredView = *acquired;
            if (acquiredView.sampleCount() == 0) {
                static_cast<void>(reader->release(acquiredView));
                break;
            }
            block.resize(channels, static_cast<Eigen::Index>(acquiredView.sampleCount()));
            const AcqError decoded = decode(acquiredView, ref(block));
            for (const auto* part : {&acquiredView.events().first, &acquiredView.events().second}) {
                events.insert(events.end(), part->begin(), part->end());
            }
            const std::uint64_t first = acquiredView.firstSample();
            if (reader->release(acquiredView).ok() && decoded.ok()) {
                for (Eigen::Index i = 0; i < block.cols(); ++i) {
                    sweep.col(static_cast<Eigen::Index>((first + static_cast<std::uint64_t>(i)) % static_cast<std::uint64_t>(width))) = block.col(i);
                }
                next = first + static_cast<std::uint64_t>(block.cols());
                added = true;
            }
        }
        if (added) {
            const auto bar = static_cast<int>(next % static_cast<std::uint64_t>(width));
            // Events older than one sweep have been overwritten.
            std::erase_if(events, [&](const AcqEvent& e) { return e.sample + static_cast<std::uint64_t>(width) < next; });
            std::vector<TraceMarkers::Event> markers;
            markers.reserve(events.size() + 1);
            for (const AcqEvent& e : events) {
                markers.push_back({static_cast<int>(e.sample % static_cast<std::uint64_t>(width)), e.code, Color::black(), std::to_string(e.code)});
            }
            markers.push_back({bar, 0, Color{0, 110, 230}, "now"});
            // The time ruler lays out the chips from left to right.
            std::sort(markers.begin(), markers.end(), [](const auto& a, const auto& b) { return a.sample < b.sample; });
            model.setData(sweep, 0);
            browser.set_events(std::move(markers));
        }
        const bool timeUp = duration > 0.0 && std::chrono::steady_clock::now() - startTime >= std::chrono::duration<double>(duration);
        if (ended || timeUp || !view.isVisible()) {
            timer.stop();
            shotSaved = screenshot.empty() || renderWindow(browser, view.size()).save(QString::fromStdString(screenshot));
            QCoreApplication::quit();
        }
    });
    timer.start(33);
    QApplication::exec();
    device.close();

    if (!shotSaved) {
        std::print(stderr, "mne_acq: cannot write {}\n", screenshot);
        return 2;
    }
    std::print("Showed {} samples\n", next);
    return 0;
}
