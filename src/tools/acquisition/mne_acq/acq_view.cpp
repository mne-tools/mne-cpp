//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    mne_acq view without a toolkit: channels, sweep, events and screenshot of the live trace display.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_view.h"

#include <mne/acq/fiff/acq_fiff.h>
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

// Scale map keys of the MEG gradiometers and magnetometers, below the FIFF channel kinds
constexpr int kMegGradKey = -1;
constexpr int kMegMagKey = -2;

// Amplitude scales in physical units, as in the raw-data browsers of MNE-CPP
std::map<int, float> defaultScales()
{
    return {{kMegGradKey, 400e-13F},
            {kMegMagKey, 1.2e-12F},
            {FIFFV_EEG_CH, 30e-6F},
            {FIFFV_EOG_CH, 150e-6F},
            {FIFFV_EMG_CH, 1e-3F},
            {FIFFV_ECG_CH, 1e-3F},
            {FIFFV_STIM_CH, 5.0F},
            {FIFFV_MISC_CH, 1.0F}};
}

// Dark colours, readable on the light background; none uses the signal colour
std::optional<Color> colorForKind(int kind)
{
    switch (kind) {
        case FIFFV_MEG_CH:
            return Color{20, 90, 180, 255};
        case FIFFV_EEG_CH:
            return Color{170, 55, 10, 255};
        case FIFFV_EOG_CH:
            return Color{130, 0, 130, 255};
        case FIFFV_ECG_CH:
            return Color{190, 15, 45, 255};
        case FIFFV_EMG_CH:
            return Color{20, 110, 20, 255};
        case FIFFV_STIM_CH:
            return Color{180, 100, 0, 255};
        default:
            return std::nullopt;
    }
}

std::string typeLabel(const ChannelInfo& info)
{
    switch (info.kind) {
        case FIFFV_MEG_CH:
            return info.unit == FIFF_UNIT_T_M ? "MEG grad" : "MEG mag";
        case FIFFV_EEG_CH:
            return "EEG";
        case FIFFV_EOG_CH:
            return "EOG";
        case FIFFV_ECG_CH:
            return "ECG";
        case FIFFV_EMG_CH:
            return "EMG";
        case FIFFV_STIM_CH:
            return "STIM";
        default:
            return "MISC";
    }
}

std::vector<TraceBuffer::ChannelSpec> channelSpecs(const Info& info)
{
    std::vector<TraceBuffer::ChannelSpec> specs;
    specs.reserve(info.chs.size());
    for (std::size_t ch = 0; ch < info.chs.size(); ++ch) {
        const ChannelInfo& chInfo = info.chs[ch];
        TraceBuffer::ChannelSpec spec;
        spec.name = ch < info.ch_names.size() ? info.ch_names[ch] : chInfo.ch_name;
        spec.type_label = typeLabel(chInfo);
        spec.color = colorForKind(chInfo.kind);
        if (chInfo.kind == FIFFV_MEG_CH) {
            const bool grad = chInfo.unit == FIFF_UNIT_T_M;
            spec.scale_keys = {grad ? kMegGradKey : kMegMagKey, FIFFV_MEG_CH};
            spec.default_scale = grad ? 400e-13F : 1.2e-12F;
        } else {
            spec.scale_keys = {chInfo.kind};
        }
        spec.bad = std::ranges::contains(info.bads, spec.name);
        specs.push_back(std::move(spec));
    }
    return specs;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AcqView::AcqView(AcquisitionDevice& device, double window)
: m_device(device)
, m_window(window)
{
    m_buffer.set_scale_map(defaultScales());
    m_buffer.set_signal_color(Color{0, 128, 0, 255});
    m_buffer.add_listener([this](TraceBuffer::Change /*change*/) { m_browser.data_changed(); });
    m_browser.set_source(&m_buffer);
    TraceBrowserClient::Callbacks callbacks;
    callbacks.channel_bad_toggled = [this](int channel, bool bad) {
        m_buffer.set_channel_bad(channel, bad);
    };
    callbacks.detrend_cycle_requested = [this] {
        // None, mean, linear, none: the cycle of the key D
        const Detrend mode = m_buffer.detrend();
        m_buffer.set_detrend(mode == Detrend::None ? Detrend::Mean : mode == Detrend::Mean ? Detrend::Linear
                                                                                           : Detrend::None);
    };
    m_browser.set_callbacks(std::move(callbacks));
}

//=============================================================================================================

std::string AcqView::open()
{
    auto reader = m_device.stream().reader(StreamReader::ReadMode::Lossless);
    if (!reader) {
        return reader.error().text();
    }
    m_reader.emplace(std::move(*reader));
    const auto streamInfo = m_reader->stream().info();
    const auto fiffInfo = to_info(*streamInfo);
    if (!fiffInfo) {
        return fiffInfo.error().text();
    }
    m_channels = static_cast<Eigen::Index>(streamInfo->channels.size());
    // Sweep display: a fixed window that the newest samples overwrite from left to right, so traces stand still.
    m_width = std::max<Eigen::Index>(2, static_cast<Eigen::Index>(std::lround(m_window * streamInfo->sfreq)));

    m_buffer.set_channels(channelSpecs(*fiffInfo));
    m_browser.set_sfreq(fiffInfo->sfreq);
    m_browser.set_overview_visible(false);
    m_browser.set_window_seconds(m_window);
    m_sweep = Eigen::MatrixXd::Zero(m_channels, m_width);
    m_browser.set_file_bounds(0, static_cast<int>(m_width) - 1);
    m_buffer.set_data(m_sweep, 0);
    m_browser.scroll_to_sample(0, false);
    return {};
}

//=============================================================================================================

std::string AcqView::start()
{
    const StreamError started = m_device.start();
    return started.ok() ? std::string() : started.text();
}

//=============================================================================================================

void AcqView::poll()
{
    if (!m_reader) {
        return;
    }
    const auto width = static_cast<std::uint64_t>(m_width);
    bool added = false;
    for (;;) {
        // At least one sample: with none, acquire() returns an empty view instead of EndOfStream at the end
        auto acquired = m_reader->acquire(1, 0ms);
        if (!acquired) {
            const StreamErrorCode code = acquired.error().code();
            m_ended = code == StreamErrorCode::EndOfStream || code == StreamErrorCode::DeviceStopped;
            break;
        }
        SampleBlock& acquiredView = *acquired;
        if (acquiredView.sampleCount() == 0) {
            static_cast<void>(m_reader->release(acquiredView));
            break;
        }
        m_block.resize(m_channels, static_cast<Eigen::Index>(acquiredView.sampleCount()));
        const auto destination = StridedMatrixRef<double>::columnMajor(m_block.data(), static_cast<std::size_t>(m_channels), acquiredView.sampleCount());
        const StreamError decoded = decode(acquiredView, destination);
        for (const auto* part : {&acquiredView.events().first, &acquiredView.events().second}) {
            m_events.insert(m_events.end(), part->begin(), part->end());
        }
        const std::uint64_t first = acquiredView.firstSample();
        if (m_reader->release(acquiredView).ok() && decoded.ok()) {
            for (Eigen::Index i = 0; i < m_block.cols(); ++i) {
                m_sweep.col(static_cast<Eigen::Index>((first + static_cast<std::uint64_t>(i)) % width)) = m_block.col(i);
            }
            m_next = first + static_cast<std::uint64_t>(m_block.cols());
            added = true;
        }
    }
    if (!added) {
        return;
    }
    const auto bar = static_cast<int>(m_next % width);
    // Events older than one sweep have been overwritten.
    std::erase_if(m_events, [&](const StreamEvent& e) { return e.sample + width < m_next; });
    std::vector<TraceMarkers::Event> markers;
    markers.reserve(m_events.size() + 1);
    for (const StreamEvent& e : m_events) {
        markers.push_back({static_cast<int>(e.sample % width), e.code, Color::black(), std::to_string(e.code)});
    }
    markers.push_back({bar, 0, Color{0, 110, 230}, "now"});
    // The time ruler lays out the chips from left to right.
    std::sort(markers.begin(), markers.end(), [](const auto& a, const auto& b) { return a.sample < b.sample; });
    m_buffer.set_data(m_sweep, 0);
    m_browser.set_events(std::move(markers));
}

//=============================================================================================================

std::string AcqView::title() const
{
    return "mne_acq view " + m_device.description().uri;
}

//=============================================================================================================

bool AcqView::save_screenshot(const std::string& path, int width, int height)
{
    RenderSurfaceSize surface;
    surface.width = width;
    surface.height = height;
    surface.pixel_width = width;
    surface.pixel_height = height;
    m_browser.resize(surface);
    GPUFrameTarget target;
    target.pixel_width = width;
    target.pixel_height = height;
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    const GPUFrame frame = m_browser.frame(target); // before its resources: the order of arguments is unspecified
    const Image image = renderer.render(frame, m_browser.resources());
    // The browser paints an opaque background; compose over white all the same
    RasterImage rgb(image.width, image.height, RGB{255, 255, 255});
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.blend_pixel(x, y, RGB{c.r, c.g, c.b}, c.a);
        }
    }
    return image.width > 0 && image.height > 0 && rgb.save_png(path_from_utf8(path)).has_value();
}
