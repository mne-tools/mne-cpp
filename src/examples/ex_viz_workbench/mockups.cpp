//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mockups.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The screens of the new MNE Scan: data of the MNE sample recording (or synthetic data), views painted on
 *           canvases, generated device and node panels, all in a WorkbenchShell.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mockups.h"

#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/mri/mri.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace workbench_example
{

namespace
{

/** Index of (x, y) in a row-major grid of the given width. */
std::size_t cell(int x, int y, int width)
{
    return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
}

//=============================================================================================================
// Data
//=============================================================================================================

/** A channel of a trace view: its samples already in display units. */
struct TraceChannel
{
    std::string name;
    Theme::TraceType type = Theme::TraceType::Misc;
    std::vector<float> samples;
    double scale = 1.0; // Display units per row half-height
    bool bad = false;
};

/** A stretch of traces with its events. */
struct TraceSet
{
    std::vector<TraceChannel> channels;
    double sfreq = 1000.0;
    double start = 0.0;
    std::vector<std::pair<double, int>> events; // Time in seconds from start, code
};

/** Evoked responses in display units, with sensor positions on the head plane. */
struct EvokedSet
{
    std::vector<std::vector<float>> grad; // fT/cm
    std::vector<std::vector<float>> mag;  // fT
    std::vector<Point> magPositions;
    std::vector<double> times; // s
    int nave = 55;
};

/** All data of the screens, loaded once. */
struct ScreenData
{
    TraceSet meg;
    TraceSet eeg;
    EvokedSet evoked;
    std::vector<float> slice; // 256 x 256, 0..1
    int sliceSize = 0;
    bool realRaw = false;
    bool realEvoked = false;
    bool realMri = false;
};

/** Synthetic traces with alpha, line noise and occasional spikes, for runs without the sample data. */
TraceSet synthetic_traces(const std::vector<std::pair<std::string, Theme::TraceType>>& channels, double sfreq, double seconds, unsigned seed)
{
    TraceSet set;
    set.sfreq = sfreq;
    set.start = 42.0;
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 0.25);
    const auto samples = static_cast<int>(sfreq * seconds);
    for (std::size_t c = 0; c < channels.size(); ++c) {
        TraceChannel channel;
        channel.name = channels[c].first;
        channel.type = channels[c].second;
        channel.samples.reserve(static_cast<std::size_t>(samples));
        const double alpha = 9.0 + 0.3 * static_cast<double>(c % 5);
        double drift = 0.0;
        for (int s = 0; s < samples; ++s) {
            const double t = s / sfreq;
            drift = 0.995 * drift + noise(rng) * 0.08;
            double v = 0.45 * std::sin(2.0 * std::numbers::pi * alpha * t + static_cast<double>(c)) * (0.6 + 0.4 * std::sin(0.7 * t + static_cast<double>(c))) +
                0.25 * std::sin(2.0 * std::numbers::pi * 3.1 * t + 0.5 * static_cast<double>(c)) + drift + 0.12 * noise(rng);
            if (channel.type == Theme::TraceType::EOG) {
                v = 0.15 * noise(rng) + 2.4 * std::exp(-std::pow((std::fmod(t, 4.3) - 2.0) / 0.12, 2.0));
            }
            if (channel.type == Theme::TraceType::Stimulus) {
                v = std::fmod(t, 1.1) < 0.05 ? (static_cast<int>(t / 1.1) % 4 == 0 ? 1.6 : 0.8) : 0.0;
            }
            channel.samples.push_back(static_cast<float>(v));
        }
        set.channels.push_back(std::move(channel));
    }
    for (int stepIndex = 0; 0.35 + 1.1 * static_cast<double>(stepIndex) < seconds; ++stepIndex) {
        const double t = 0.35 + 1.1 * static_cast<double>(stepIndex);
        set.events.emplace_back(t, static_cast<int>(t / 1.1) % 4 == 0 ? 2 : 1);
    }
    return set;
}

/** Reads the MEG and EEG channels shown in the raw browser from the sample recording. */
bool read_sample_raw(const std::filesystem::path& file, ScreenData& data)
{
    if (!std::filesystem::exists(file)) {
        return false;
    }
    mne::Expected<mne::Raw> raw = mne::read_raw_fif(file);
    if (!raw) {
        return false;
    }
    const std::vector<std::pair<std::string, Theme::TraceType>> megNames = {
        {"MEG 0113", Theme::TraceType::MEGGradiometer}, {"MEG 0112", Theme::TraceType::MEGGradiometer}, {"MEG 0122", Theme::TraceType::MEGGradiometer}, {"MEG 0123", Theme::TraceType::MEGGradiometer}, {"MEG 0132", Theme::TraceType::MEGGradiometer}, {"MEG 0133", Theme::TraceType::MEGGradiometer}, {"MEG 0143", Theme::TraceType::MEGGradiometer}, {"MEG 0142", Theme::TraceType::MEGGradiometer}, {"MEG 0213", Theme::TraceType::MEGGradiometer}, {"MEG 0212", Theme::TraceType::MEGGradiometer}, {"MEG 0111", Theme::TraceType::MEGMagnetometer}, {"MEG 0121", Theme::TraceType::MEGMagnetometer}, {"MEG 0131", Theme::TraceType::MEGMagnetometer}, {"MEG 0141", Theme::TraceType::MEGMagnetometer}, {"EEG 001", Theme::TraceType::EEG}, {"EEG 002", Theme::TraceType::EEG}, {"EEG 003", Theme::TraceType::EEG}, {"EEG 004", Theme::TraceType::EEG}, {"EEG 005", Theme::TraceType::EEG}, {"EEG 006", Theme::TraceType::EEG}, {"EEG 053", Theme::TraceType::EEG}, {"EOG 061", Theme::TraceType::EOG}, {"STI 014", Theme::TraceType::Stimulus}};
    std::vector<int> picks;
    std::vector<std::pair<std::string, Theme::TraceType>> found;
    for (const auto& [name, type] : megNames) {
        const auto it = std::ranges::find(raw->info.ch_names, name);
        if (it != raw->info.ch_names.end()) {
            picks.push_back(static_cast<int>(it - raw->info.ch_names.begin()));
            found.emplace_back(name, type);
        }
    }
    if (picks.empty()) {
        return false;
    }
    Eigen::RowVectorXi sel(static_cast<Eigen::Index>(picks.size()));
    for (std::size_t i = 0; i < picks.size(); ++i) {
        sel(static_cast<Eigen::Index>(i)) = picks[i];
    }
    const double sfreq = raw->info.sfreq;
    const double start = 42.0;
    const double seconds = 10.0;
    Eigen::MatrixXd values;
    Eigen::MatrixXd times;
    const auto from = static_cast<std::int32_t>(raw->first_samp + std::lround(start * sfreq));
    const auto to = static_cast<std::int32_t>(from + std::lround(seconds * sfreq) - 1);
    if (!raw->read_raw_segment(values, times, from, to, sel)) {
        return false;
    }
    TraceSet set;
    set.sfreq = sfreq;
    set.start = start;
    for (std::size_t i = 0; i < found.size(); ++i) {
        TraceChannel channel;
        channel.name = found[i].first;
        channel.type = found[i].second;
        channel.bad = channel.name == "EEG 053";
        const Eigen::RowVectorXd row = values.row(static_cast<Eigen::Index>(i));
        const double mean = row.mean();
        double scale = 1.0;
        switch (channel.type) {
            case Theme::TraceType::MEGGradiometer:
                scale = 6.0e-11; // 60 fT/cm
                break;
            case Theme::TraceType::MEGMagnetometer:
                scale = 2.5e-12;
                break;
            case Theme::TraceType::EEG:
                scale = 6.0e-5;
                break;
            case Theme::TraceType::EOG:
                scale = 1.5e-4;
                break;
            default:
                scale = std::max(1.0, row.cwiseAbs().maxCoeff());
                break;
        }
        channel.samples.reserve(static_cast<std::size_t>(row.size()));
        for (Eigen::Index s = 0; s < row.size(); ++s) {
            const double v = channel.type == Theme::TraceType::Stimulus ? row(s) / scale * 1.6 : (row(s) - mean) / scale;
            channel.samples.push_back(static_cast<float>(v));
        }
        if (channel.type == Theme::TraceType::Stimulus) {
            for (Eigen::Index s = 1; s < row.size(); ++s) {
                if (row(s) > 0.0 && row(s - 1) == 0.0) {
                    set.events.emplace_back(static_cast<double>(s) / sfreq, static_cast<int>(row(s)));
                }
            }
        }
        set.channels.push_back(std::move(channel));
    }
    data.meg = std::move(set);
    // The EEG of the MRI screen: the same recording's electrodes
    TraceSet eeg;
    eeg.sfreq = sfreq;
    eeg.start = start;
    eeg.events = data.meg.events;
    for (const TraceChannel& channel : data.meg.channels) {
        if (channel.type == Theme::TraceType::EEG && !channel.bad) {
            eeg.channels.push_back(channel);
        }
    }
    data.eeg = std::move(eeg);
    return true;
}

/** Projects positions on a sphere-like surface to a plane, azimuthal equidistant around the top. */
std::vector<Point> head_plane(const std::vector<Eigen::Vector3f>& positions)
{
    Eigen::Vector3f center = Eigen::Vector3f::Zero();
    for (const Eigen::Vector3f& p : positions) {
        center += p;
    }
    center /= static_cast<float>(std::max<std::size_t>(1, positions.size()));
    center.z() -= 0.04f;
    std::vector<Point> plane;
    plane.reserve(positions.size());
    for (const Eigen::Vector3f& p : positions) {
        const Eigen::Vector3f d = (p - center).normalized();
        const double theta = std::acos(std::clamp(static_cast<double>(d.z()), -1.0, 1.0));
        const double phi = std::atan2(static_cast<double>(d.y()), static_cast<double>(d.x()));
        plane.push_back({theta * std::cos(phi), theta * std::sin(phi)});
    }
    return plane;
}

bool read_sample_evoked(const std::filesystem::path& file, ScreenData& data)
{
    if (!std::filesystem::exists(file)) {
        return false;
    }
    mne::Expected<mne::Evoked> evoked = mne::read_evoked(file, 0, std::make_pair(-0.2f, 0.0f));
    if (!evoked) {
        return false;
    }
    EvokedSet set;
    set.nave = evoked->nave;
    for (Eigen::Index s = 0; s < evoked->times.size(); ++s) {
        set.times.push_back(evoked->times(s));
    }
    std::vector<Eigen::Vector3f> magPositions;
    for (std::size_t c = 0; c < evoked->info.chs.size(); ++c) {
        const mne::ChannelInfo& ch = evoked->info.chs[c];
        if (ch.kind != FIFFV_MEG_CH) {
            continue;
        }
        if (std::ranges::find(evoked->info.bads, ch.ch_name) != evoked->info.bads.end()) {
            continue;
        }
        std::vector<float> row;
        row.reserve(static_cast<std::size_t>(evoked->data.cols()));
        const bool gradiometer = ch.unit == FIFF_UNIT_T_M;
        for (Eigen::Index s = 0; s < evoked->data.cols(); ++s) {
            const double v = evoked->data(static_cast<Eigen::Index>(c), s);
            row.push_back(static_cast<float>(gradiometer ? v * 1e13 : v * 1e15));
        }
        if (gradiometer) {
            set.grad.push_back(std::move(row));
        } else {
            set.mag.push_back(std::move(row));
            magPositions.push_back(ch.chpos.r0);
        }
    }
    if (set.grad.empty() || set.mag.empty()) {
        return false;
    }
    set.magPositions = head_plane(magPositions);
    data.evoked = std::move(set);
    return true;
}

/** An N100m-like evoked response on a helmet of magnetometers, for runs without the sample data. */
EvokedSet synthetic_evoked()
{
    EvokedSet set;
    for (int s = 0; s < 421; ++s) {
        set.times.push_back(-0.1 + s * 0.5 / 420.0);
    }
    std::mt19937 rng(7); // NOLINT(bugprone-random-generator-seed): a fixed seed keeps the mockups reproducible
    std::normal_distribution<double> noise(0.0, 1.0);
    for (int ring = 0; ring < 6; ++ring) {
        const int count = 6 + ring * 8;
        for (int k = 0; k < count; ++k) {
            const double r = 0.12 + ring * 0.27;
            const double a = 2.0 * std::numbers::pi * k / count + ring * 0.3;
            set.magPositions.push_back({r * std::cos(a), r * std::sin(a)});
        }
    }
    for (std::size_t c = 0; c < set.magPositions.size(); ++c) {
        const Point p = set.magPositions[c];
        const double left = std::exp(-((p.x + 0.8) * (p.x + 0.8) + (p.y - 0.25) * (p.y - 0.25)) / 0.12) -
            std::exp(-((p.x + 0.6) * (p.x + 0.6) + (p.y + 0.35) * (p.y + 0.35)) / 0.12);
        const double right = std::exp(-((p.x - 0.8) * (p.x - 0.8) + (p.y + 0.25) * (p.y + 0.25)) / 0.12) -
            std::exp(-((p.x - 0.6) * (p.x - 0.6) + (p.y - 0.35) * (p.y - 0.35)) / 0.12);
        std::vector<float> row;
        std::vector<float> grad;
        for (const double t : set.times) {
            const double n100 = std::exp(-std::pow((t - 0.092) / 0.018, 2.0));
            const double p200 = -0.5 * std::exp(-std::pow((t - 0.19) / 0.035, 2.0));
            row.push_back(static_cast<float>(380.0 * (left + 0.8 * right) * (n100 + p200) + 12.0 * noise(rng)));
            grad.push_back(static_cast<float>(90.0 * (left - right) * (n100 + 0.6 * p200) + 6.0 * noise(rng)));
        }
        set.mag.push_back(std::move(row));
        set.grad.push_back(std::move(grad));
        set.grad.push_back(set.grad.back());
        for (float& v : set.grad.back()) {
            v = static_cast<float>(v * -0.7 + 4.0 * noise(rng));
        }
    }
    return set;
}

/** A slice of the sample subject's T1, or a head phantom without the sample data. */
void read_slice(const std::filesystem::path& file, ScreenData& data)
{
    constexpr int kSize = 256;
    data.sliceSize = kSize;
    data.slice.assign(static_cast<std::size_t>(kSize) * static_cast<std::size_t>(kSize), 0.f);
    mne::MRIVolume volume;
    if (std::filesystem::exists(file) && volume.read(file.string()) && volume.dimX() == kSize && volume.dimY() == kSize && volume.dimZ() == kSize) {
        const std::vector<float> voxels = volume.voxelDataAsFloat();
        // FreeSurfer's conformed volumes run (x: right to left, y: superior to inferior, z: posterior to anterior);
        // an axial slice above the ventricles
        const int y = 112;
        float maximum = 1.f;
        for (int z = 0; z < kSize; ++z) {
            for (int x = 0; x < kSize; ++x) {
                const float v = voxels[cell(x, y + kSize * z, kSize)];
                data.slice[cell(x, kSize - 1 - z, kSize)] = v;
                maximum = std::max(maximum, v);
            }
        }
        for (float& v : data.slice) {
            v = std::clamp(v / (0.85f * maximum), 0.f, 1.f);
        }
        data.realMri = true;
        return;
    }
    // Ellipses of a head phantom
    struct Ellipse
    {
        double cx, cy, a, b, angle, value;
    };
    const std::array<Ellipse, 8> ellipses = {Ellipse{0.0, 0.0, 0.69, 0.92, 0.0, 1.0}, Ellipse{0.0, -0.0184, 0.6624, 0.874, 0.0, -0.8},
                                             Ellipse{0.22, 0.0, 0.11, 0.31, -18.0, -0.2}, Ellipse{-0.22, 0.0, 0.16, 0.41, 18.0, -0.2},
                                             Ellipse{0.0, 0.35, 0.21, 0.25, 0.0, 0.1}, Ellipse{0.0, 0.1, 0.046, 0.046, 0.0, 0.1},
                                             Ellipse{-0.08, -0.605, 0.046, 0.023, 0.0, 0.1}, Ellipse{0.06, -0.605, 0.023, 0.046, 0.0, 0.1}};
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const double px = (x - kSize / 2.0) / (kSize / 2.0);
            const double py = -(y - kSize / 2.0) / (kSize / 2.0);
            double v = 0.0;
            for (const Ellipse& e : ellipses) {
                const double c = std::cos(e.angle * std::numbers::pi / 180.0);
                const double s = std::sin(e.angle * std::numbers::pi / 180.0);
                const double dx = px - e.cx;
                const double dy = py - e.cy;
                const double u = (dx * c + dy * s) / e.a;
                const double w = (-dx * s + dy * c) / e.b;
                if (u * u + w * w <= 1.0) {
                    v += e.value;
                }
            }
            data.slice[cell(x, y, kSize)] = static_cast<float>(std::clamp(v, 0.0, 1.0));
        }
    }
}

const ScreenData& screen_data(const std::filesystem::path& data_dir)
{
    static std::map<std::filesystem::path, ScreenData> cache;
    auto it = cache.find(data_dir);
    if (it != cache.end()) {
        return it->second;
    }
    ScreenData data;
    const std::filesystem::path meg = data_dir / "MEG" / "sample";
    data.realRaw = read_sample_raw(meg / "sample_audvis_raw.fif", data);
    if (!data.realRaw) {
        data.meg = synthetic_traces({{"MEG 0113", Theme::TraceType::MEGGradiometer}, {"MEG 0112", Theme::TraceType::MEGGradiometer}, {"MEG 0122", Theme::TraceType::MEGGradiometer}, {"MEG 0123", Theme::TraceType::MEGGradiometer}, {"MEG 0132", Theme::TraceType::MEGGradiometer}, {"MEG 0133", Theme::TraceType::MEGGradiometer}, {"MEG 0111", Theme::TraceType::MEGMagnetometer}, {"MEG 0121", Theme::TraceType::MEGMagnetometer}, {"EEG 001", Theme::TraceType::EEG}, {"EEG 002", Theme::TraceType::EEG}, {"EEG 003", Theme::TraceType::EEG}, {"EEG 004", Theme::TraceType::EEG}, {"EOG 061", Theme::TraceType::EOG}, {"STI 014", Theme::TraceType::Stimulus}},
                                    600.0, 10.0, 3);
        data.eeg = synthetic_traces({{"Fp1", Theme::TraceType::EEG}, {"Fp2", Theme::TraceType::EEG}, {"F3", Theme::TraceType::EEG}, {"F4", Theme::TraceType::EEG}, {"C3", Theme::TraceType::EEG}, {"C4", Theme::TraceType::EEG}, {"P3", Theme::TraceType::EEG}, {"P4", Theme::TraceType::EEG}, {"O1", Theme::TraceType::EEG}, {"O2", Theme::TraceType::EEG}},
                                    600.0, 10.0, 5);
    }
    data.realEvoked = read_sample_evoked(meg / "sample_audvis-ave.fif", data);
    if (!data.realEvoked) {
        data.evoked = synthetic_evoked();
    }
    read_slice(data_dir / "subjects" / "sample" / "mri" / "T1.mgz", data);
    return cache.emplace(data_dir, std::move(data)).first->second;
}

//=============================================================================================================
// Views painted on canvases
//=============================================================================================================

/** A view whose content a function paints; the content is drawn again only when it changes. */
class PaintedView : public mne::viz::RenderSurfaceClient
{
public:
    using Paint = std::function<void(Canvas& canvas, const Rect& area, const Theme& theme, const TextMetrics& metrics)>;

    PaintedView(const Theme& theme, Paint paint)
    : m_theme(theme)
    , m_paint(std::move(paint))
    {
    }

    void set_text_metrics(const TextMetrics* metrics) override
    {
        m_metrics = metrics ? metrics : &m_approximate;
        ++m_revision;
    }

    void resize(const RenderSurfaceSize& size) override
    {
        m_width = size.width;
        m_height = size.height;
        ++m_revision;
    }

    void changed()
    {
        ++m_revision;
        if (RenderSurface* s = surface()) {
            s->request_update();
        }
    }

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
        if (m_width <= 0.0) {
            m_width = target.pixel_width / ratio;
            m_height = target.pixel_height / ratio;
        }
        m_compositor.begin(target, m_theme.surface);
        m_compositor.add_layer("content", Rect{0.0, 0.0, m_width, m_height}, m_revision, [this]() {
            Canvas canvas(m_width, m_height, m_theme.surface);
            canvas.set_antialiasing(true);
            m_paint(canvas, Rect{0.0, 0.0, m_width, m_height}, m_theme, *m_metrics);
            return canvas.take();
        });
        return m_compositor.finish();
    }

    const GPUResources& resources() const override
    {
        return m_compositor.resources();
    }

private:
    const Theme& m_theme;
    Paint m_paint;
    ApproximateTextMetrics m_approximate;
    const TextMetrics* m_metrics = &m_approximate;
    SurfaceCompositor m_compositor;
    double m_width = 0.0;
    double m_height = 0.0;
    std::uint64_t m_revision = 1;
};

/** A calm diverging map: blue below zero, a light grey at zero, red above; @p v from -1 to 1. */
Color diverging(double v, bool dark)
{
    // On dark surfaces the centre is a dim grey, so the map does not glare
    const std::array<double, 3> centre = dark ? std::array<double, 3>{58.0, 64.0, 74.0} : std::array<double, 3>{240.0, 242.0, 245.0};
    const std::array<std::array<double, 3>, 5> stops = {std::array<double, 3>{33.0, 102.0, 172.0}, std::array<double, 3>{103.0, 169.0, 207.0}, centre,
                                                        std::array<double, 3>{239.0, 138.0, 98.0}, std::array<double, 3>{178.0, 24.0, 43.0}};
    const double x = (std::clamp(v, -1.0, 1.0) + 1.0) * 2.0;
    const auto i = static_cast<std::size_t>(std::min(3.0, std::floor(x)));
    const double f = x - static_cast<double>(i);
    const auto mix = [&](std::size_t c) {
        return static_cast<std::uint8_t>(std::lround(stops[i][c] + (stops[i + 1][c] - stops[i][c]) * f));
    };
    return Color{mix(0), mix(1), mix(2), 255};
}

Pen round_pen(Color color, double width)
{
    Pen pen{color, width};
    pen.cap = LineCap::Round;
    pen.join = LineJoin::Round;
    return pen;
}

std::string format(const char* pattern, double value)
{
    std::array<char, 64> text{};
    std::snprintf(text.data(), text.size(), pattern, value);
    return text.data();
}

/** Traces of a set as a clinical browser: labels, row bands, min/max columns, events and a time ruler. */
void paint_traces(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics, const TraceSet& set, double sweep, bool showRuler,
                  const std::vector<std::tuple<double, double, std::string>>& annotations)
{
    const ChromePainter painter(canvas, t, metrics);
    const double gutter = 96.0;
    const double ruler = showRuler ? 40.0 : 0.0;
    const Rect plot{area.x + gutter, area.y + 54.0, area.width - gutter - 12.0, area.height - ruler - 58.0};
    const std::size_t n = set.channels.size();
    if (n == 0 || plot.width < 20.0) {
        return;
    }
    const double rowHeight = plot.height / static_cast<double>(n);
    const std::size_t samples = set.channels.front().samples.size();
    const double seconds = static_cast<double>(samples) / set.sfreq;

    // Time grid every second
    for (int s = 0; s <= static_cast<int>(seconds); ++s) {
        const double x = std::round(plot.x + plot.width * s / seconds) + 0.5;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({x, plot.y}, {x, plot.bottom()});
    }
    // Annotations as shaded spans
    for (const auto& [from, to, label] : annotations) {
        const double x0 = plot.x + plot.width * from / seconds;
        const double x1 = plot.x + plot.width * to / seconds;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.alarm_medium, t.is_dark ? 30 : 34)));
        canvas.draw_rect(Rect{x0, plot.y, x1 - x0, plot.height});
        const Font font = t.font(t.caption_font_size, true);
        const double w = painter.text_width(font, label) + 12.0;
        canvas.set_brush(Brush::solid(with_alpha(t.alarm_medium, t.is_dark ? 70 : 90)));
        canvas.draw_rounded_rect(Rect{x0, plot.bottom() - 20.0, w, 16.0}, 4.0, 4.0);
        painter.text(Rect{x0, plot.bottom() - 20.0, w, 16.0}, label, font, t.is_dark ? t.text : Color{80, 50, 0}, Align::Center);
    }

    const Font labelFont = t.mono_font(t.caption_font_size);
    for (std::size_t c = 0; c < n; ++c) {
        const TraceChannel& channel = set.channels[c];
        const double cy = plot.y + rowHeight * (static_cast<double>(c) + 0.5);
        const Color color = t.trace_color(channel.type);
        // Type mark and name in the gutter
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(color));
        canvas.draw_rounded_rect(Rect{area.x + 12.0, cy - 6.0, 3.0, 12.0}, 1.5, 1.5);
        painter.text(Rect{area.x + 22.0, cy - 9.0, gutter - 28.0, 18.0}, channel.name, labelFont, channel.bad ? t.subtle_text : t.muted_text);
        if (channel.bad) {
            canvas.set_pen(Pen{with_alpha(t.negative, 120), 1.0});
            canvas.draw_line({area.x + 22.0, cy}, {area.x + 22.0 + painter.text_width(labelFont, channel.name), cy});
        }
        // Min and max per column
        const auto columns = static_cast<int>(plot.width * 1.5);
        std::vector<Point> line;
        line.reserve(static_cast<std::size_t>(columns) * 2);
        const double half = rowHeight * 0.48;
        for (int x = 0; x < columns; ++x) {
            const auto s0 = static_cast<std::size_t>(static_cast<double>(x) / columns * static_cast<double>(samples));
            const auto s1 = std::min(samples, static_cast<std::size_t>(static_cast<double>(x + 1) / columns * static_cast<double>(samples)) + 1);
            float lo = channel.samples[s0];
            float hi = lo;
            for (std::size_t s = s0; s < s1; ++s) {
                lo = std::min(lo, channel.samples[s]);
                hi = std::max(hi, channel.samples[s]);
            }
            const double px = plot.x + plot.width * x / columns;
            const auto clampY = [&](double v) {
                return std::clamp(cy - v * half, cy - rowHeight * 0.9, cy + rowHeight * 0.9);
            };
            line.push_back({px, clampY(x % 2 == 0 ? lo : hi)});
            line.push_back({px, clampY(x % 2 == 0 ? hi : lo)});
        }
        canvas.save();
        canvas.clip_rect(plot);
        canvas.set_pen(Pen{channel.bad ? with_alpha(color, 70) : color, 0.9});
        canvas.set_brush(Brush{});
        canvas.draw_polyline(line);
        canvas.restore();
    }

    // Events: a line across the traces and a label below them, unless it would cover the previous label
    double labelsEnd = -1e9;
    for (const auto& [time, code] : set.events) {
        if (time < 0.0 || time > seconds) {
            continue;
        }
        const double x = std::round(plot.x + plot.width * time / seconds) + 0.5;
        const Color color = code == 2 || code == 4 ? t.trace_color(Theme::TraceType::EOG) : (code == 32 || code == 5 ? t.lime : t.accent_foreground);
        canvas.set_pen(Pen{with_alpha(color, t.is_dark ? 70 : 60), 1.0});
        canvas.draw_line({x, plot.y}, {x, plot.bottom() + 2.0});
        const std::string label = std::to_string(code);
        const Font font = t.mono_font(t.caption_font_size);
        const double w = std::max(16.0, painter.text_width(font, label) + 8.0);
        if (x - w / 2.0 < labelsEnd + 2.0) {
            continue;
        }
        labelsEnd = x + w / 2.0;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(color));
        canvas.draw_rounded_rect(Rect{x - w / 2.0, plot.bottom() + 2.0, w, 14.0}, 4.0, 4.0);
        painter.text(Rect{x - w / 2.0, plot.bottom() + 2.0, w, 14.0}, label, font, t.is_dark ? Color{12, 16, 22} : Color::white(), Align::Center);
    }

    // The sweep of live data: the newest samples arrive at the cursor
    if (sweep >= 0.0) {
        const double x = plot.x + plot.width * sweep;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::linear_gradient({x, 0.0}, {x + 36.0, 0.0}, {{0.0, with_alpha(t.surface, 255)}, {1.0, with_alpha(t.surface, 0)}}));
        canvas.draw_rect(Rect{x, plot.y, 36.0, plot.height});
        canvas.set_brush(Brush::solid(t.accent_foreground));
        canvas.draw_rect(Rect{x - 1.0, plot.y, 2.0, plot.height});
    }

    if (showRuler) {
        const double y = plot.bottom() + 20.0;
        const Font font = t.mono_font(t.caption_font_size);
        for (int s = 0; s <= static_cast<int>(seconds); ++s) {
            const double x = plot.x + plot.width * s / seconds;
            const std::string label = format("%.0f s", set.start + s);
            painter.text(Rect{x - 30.0, y, 60.0, 16.0}, label, font, t.subtle_text, Align::Center);
        }
    }
}

/** Gradiometer butterfly with the global field power and the N100m peak. */
void paint_butterfly(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics, const EvokedSet& evoked)
{
    const ChromePainter painter(canvas, t, metrics);
    const Rect plot{area.x + 56.0, area.y + 54.0, area.width - 76.0, area.height - 86.0};
    const double t0 = -0.1;
    const double t1 = 0.4;
    double peak = 1.0;
    for (const std::vector<float>& row : evoked.grad) {
        for (std::size_t s = 0; s < row.size(); ++s) {
            if (evoked.times[s] >= t0 && evoked.times[s] <= t1) {
                peak = std::max(peak, static_cast<double>(std::abs(row[s])));
            }
        }
    }
    const double range = std::ceil(peak / 50.0) * 50.0;
    const auto xOf = [&](double time) {
        return plot.x + (time - t0) / (t1 - t0) * plot.width;
    };
    const auto yOf = [&](double v) {
        return plot.center().y - v / range * plot.height / 2.0;
    };
    // Baseline and axes
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_rect(Rect{plot.x, plot.y, xOf(0.0) - plot.x, plot.height});
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    for (int ms = -100; ms <= 400; ms += 100) {
        const double x = std::round(xOf(ms / 1000.0)) + 0.5;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({x, plot.y}, {x, plot.bottom()});
        painter.text(Rect{x - 30.0, plot.bottom() + 6.0, 60.0, 14.0}, std::to_string(ms) + (ms == 400 ? " ms" : ""), tickFont, t.subtle_text, Align::Center);
    }
    for (int k = -2; k <= 2; ++k) {
        const double v = range * k / 2.0;
        const double y = std::round(yOf(v)) + 0.5;
        canvas.set_pen(Pen{k == 0 ? t.border_strong : t.separator, 1.0});
        canvas.draw_line({plot.x, y}, {plot.right(), y});
        if (k > -2) {
            painter.text(Rect{area.x + 4.0, y - 7.0, 46.0, 14.0}, format("%.0f", v), tickFont, t.subtle_text, Align::Right | Align::VCenter);
        }
    }
    painter.text(Rect{area.x + 4.0, plot.bottom() - 7.0, 46.0, 14.0}, "fT/cm", tickFont, t.subtle_text, Align::Right | Align::VCenter);
    // Stimulus
    Pen stim{t.accent_foreground, 1.2};
    stim.style = LineStyle::Dash;
    canvas.set_pen(stim);
    canvas.draw_line({xOf(0.0), plot.y}, {xOf(0.0), plot.bottom()});

    // Traces
    canvas.save();
    canvas.clip_rect(plot);
    const Color traceColor = t.trace_color(Theme::TraceType::MEGGradiometer);
    std::vector<double> gfp(evoked.times.size(), 0.0);
    for (const std::vector<float>& row : evoked.grad) {
        std::vector<Point> line;
        line.reserve(row.size());
        for (std::size_t s = 0; s < row.size(); ++s) {
            if (evoked.times[s] < t0 - 0.01 || evoked.times[s] > t1 + 0.01) {
                continue;
            }
            line.push_back({xOf(evoked.times[s]), yOf(row[s])});
            gfp[s] += static_cast<double>(row[s]) * row[s];
        }
        canvas.set_pen(Pen{with_alpha(traceColor, t.is_dark ? 70 : 64), 0.8});
        canvas.draw_polyline(line);
    }
    // Global field power
    std::vector<Point> power;
    std::size_t best = 0;
    for (std::size_t s = 0; s < gfp.size(); ++s) {
        gfp[s] = std::sqrt(gfp[s] / static_cast<double>(evoked.grad.size()));
        if (evoked.times[s] >= t0 && evoked.times[s] <= t1) {
            power.push_back({xOf(evoked.times[s]), yOf(gfp[s] * 2.2)});
            if (evoked.times[s] > 0.05 && evoked.times[s] < 0.15 && gfp[s] > gfp[best]) {
                best = s;
            }
        }
    }
    canvas.set_pen(round_pen(t.is_dark ? t.ice : t.accent, 2.2));
    canvas.draw_polyline(power);
    canvas.restore();

    // Peak marker
    const double px = xOf(evoked.times[best]);
    const double py = yOf(gfp[best] * 2.2);
    canvas.set_pen(Pen{with_alpha(t.ice, 220), 1.0});
    canvas.draw_line({px, plot.y}, {px, plot.bottom()});
    canvas.set_pen(Pen{t.surface, 2.0});
    canvas.set_brush(Brush::solid(t.is_dark ? t.ice : t.accent));
    canvas.draw_ellipse({px, py}, 5.0, 5.0);
    const std::string label = "N100m  " + format("%.0f ms", evoked.times[best] * 1000.0);
    const Font font = t.font(t.caption_font_size + 0.5, true);
    const double w = painter.text_width(font, label) + 16.0;
    const Rect chip{px + 10.0, py - 30.0, w, 22.0};
    painter.surface(chip, 6.0, t.surface_raised, t.border, Theme::Elevation::Raised);
    painter.text(chip, label, font, t.text, Align::Center);
    // Legend
    const std::string legend = std::to_string(evoked.grad.size()) + " gradiometers  \xC2\xB7  " + std::to_string(evoked.nave) + " averages";
    const double ly = plot.y - 34.0;
    canvas.set_pen(round_pen(t.is_dark ? t.ice : t.accent, 2.2));
    canvas.draw_line({plot.x + 12.0, ly + 7.0}, {plot.x + 26.0, ly + 7.0});
    painter.text(Rect{plot.x + 32.0, ly, 40.0, 14.0}, "GFP", t.font(t.caption_font_size, true), t.muted_text);
    painter.text(Rect{plot.x + 64.0, ly, 300.0, 14.0}, legend, t.font(t.caption_font_size), t.subtle_text);
}

/** Field map of the magnetometers at the peak, interpolated by mne_viz's TopoInterpolator. */
void paint_topomap(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics, const EvokedSet& evoked)
{
    const ChromePainter painter(canvas, t, metrics);
    std::size_t peak = 0;
    double best = -1.0;
    for (std::size_t s = 0; s < evoked.times.size(); ++s) {
        if (evoked.times[s] < 0.06 || evoked.times[s] > 0.14) {
            continue;
        }
        double power = 0.0;
        for (const std::vector<float>& row : evoked.mag) {
            power += static_cast<double>(row[s]) * row[s];
        }
        if (power > best) {
            best = power;
            peak = s;
        }
    }
    std::vector<double> values;
    values.reserve(evoked.mag.size());
    double extreme = 1.0;
    for (const std::vector<float>& row : evoked.mag) {
        values.push_back(row[peak]);
        extreme = std::max(extreme, std::abs(static_cast<double>(row[peak])));
    }
    double radius = 0.0;
    for (const Point& p : evoked.magPositions) {
        radius = std::max(radius, std::hypot(p.x, p.y));
    }
    radius *= 1.08;
    const double size = std::min(area.width - 60.0, area.height - 120.0);
    const Rect head{area.x + std::round((area.width - size) / 2.0), area.y + 40.0 + std::round((area.height - 120.0 - size) / 2.0), size, size};
    const Point c = head.center();
    const double r = size / 2.0 - 8.0;

    TopoInterpolator interpolator(evoked.magPositions, Point{0.0, 0.0}, radius);
    interpolator.set_values(values);
    constexpr int kCells = 150;
    const std::vector<double> grid = interpolator.grid(-radius, radius, -radius, radius, kCells, kCells);
    auto image = std::make_shared<Image>(Image::transparent(kCells, kCells));
    for (int y = 0; y < kCells; ++y) {
        for (int x = 0; x < kCells; ++x) {
            const double px = -1.0 + 2.0 * (x + 0.5) / kCells;
            const double py = 1.0 - 2.0 * (y + 0.5) / kCells;
            if (px * px + py * py > 1.0) {
                continue;
            }
            const double v = grid[cell(x, kCells - 1 - y, kCells)];
            if (!std::isfinite(v)) {
                continue;
            }
            image->set_pixel(x, y, diverging(v / extreme, t.is_dark));
        }
    }
    canvas.draw_image(Rect{c.x - r, c.y - r, 2.0 * r, 2.0 * r}, image, true);
    // Head outline, nose and ears
    const Color ink = t.is_dark ? t.muted_text : t.text;
    canvas.set_brush(Brush{});
    canvas.set_pen(round_pen(ink, 1.6));
    canvas.draw_ellipse(c, r, r);
    const std::array<Point, 3> nose = {Point{c.x - r * 0.1, c.y - r * 0.995}, Point{c.x, c.y - r * 1.11}, Point{c.x + r * 0.1, c.y - r * 0.995}};
    canvas.draw_polyline(nose);
    for (const double side : {-1.0, 1.0}) {
        const std::array<Point, 4> ear = {Point{c.x + side * r * 0.995, c.y - r * 0.12}, Point{c.x + side * r * 1.07, c.y - r * 0.16},
                                          Point{c.x + side * r * 1.07, c.y + r * 0.16}, Point{c.x + side * r * 0.995, c.y + r * 0.12}};
        canvas.draw_bezier(ear);
    }
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(with_alpha(ink, 110)));
    for (const Point& p : evoked.magPositions) {
        canvas.draw_ellipse({c.x + p.x / radius * r, c.y - p.y / radius * r}, 1.3, 1.3);
    }
    // Colour bar below the head
    const double barWidth = std::min(220.0, area.width - 120.0);
    const Rect bar{area.x + std::round((area.width - barWidth) / 2.0), head.bottom() + 30.0, barWidth, 8.0};
    constexpr int kSteps = 64;
    canvas.set_pen(Pen::none());
    for (int k = 0; k < kSteps; ++k) {
        canvas.set_brush(Brush::solid(diverging(2.0 * static_cast<double>(k) / (kSteps - 1) - 1.0, t.is_dark)));
        canvas.draw_rect(Rect{bar.x + bar.width * k / kSteps, bar.y, bar.width / kSteps + 0.6, bar.height});
    }
    canvas.set_brush(Brush{});
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_rect(bar);
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    painter.text(Rect{bar.x - 64.0, bar.y - 4.0, 58.0, 16.0}, format("%+.0f", -extreme), tickFont, t.subtle_text, Align::Right | Align::VCenter);
    painter.text(Rect{bar.right() + 6.0, bar.y - 4.0, 80.0, 16.0}, format("%+.0f fT", extreme), tickFont, t.subtle_text);
    painter.text(Rect{area.x + 14.0, area.y + 10.0, 200.0, 18.0}, format("%.0f ms", evoked.times[peak] * 1000.0), t.mono_font(t.font_size), t.text);
    painter.text(Rect{area.x + 14.0, area.y + 28.0, 200.0, 16.0}, "Magnetometers", t.font(t.caption_font_size), t.subtle_text);
}

/** Head position: the displacement, the coils on the head seen from above with their fits, and the last minute. */
void paint_head_position(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics)
{
    const ChromePainter painter(canvas, t, metrics);
    // Current displacement
    painter.text(Rect{area.x + 18.0, area.y + 14.0, 200.0, 34.0}, "1.8 mm", t.mono_font(t.display_font_size), t.text);
    painter.text(Rect{area.x + 18.0, area.y + 46.0, area.width - 36.0, 16.0}, "Displacement from the reference fit", t.font(t.caption_font_size + 0.5), t.muted_text);

    // Head with the coils, and the list of fits beside it
    const double size = std::min(area.width * 0.48, area.height * 0.42);
    const Rect head{area.x + 18.0, area.y + 76.0, size, size};
    const Point c{head.center().x, head.center().y + 4.0};
    const double r = size / 2.0 - 6.0;
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_ellipse(c, r + 6.0, r + 6.0);
    canvas.set_pen(round_pen(t.is_dark ? t.muted_text : t.border_strong, 1.5));
    canvas.set_brush(Brush::solid(t.surface));
    canvas.draw_ellipse({c.x + 2.0, c.y + 2.0}, r * 0.80, r * 0.92);
    const std::array<Point, 3> nose = {Point{c.x + 2.0 - r * 0.1, c.y + 2.0 - r * 0.9}, Point{c.x + 2.0, c.y + 2.0 - r * 1.03}, Point{c.x + 2.0 + r * 0.1, c.y + 2.0 - r * 0.9}};
    canvas.set_brush(Brush{});
    canvas.draw_polyline(nose);
    const std::array<std::tuple<Point, double, std::string>, 5> coils = {
        std::tuple{Point{-0.42, -0.58}, 0.996, "1"}, std::tuple{Point{0.46, -0.55}, 0.994, "2"}, std::tuple{Point{-0.74, 0.08}, 0.991, "3"},
        std::tuple{Point{0.76, 0.12}, 0.962, "4"}, std::tuple{Point{0.02, 0.62}, 0.993, "5"}};
    const double listX = head.right() + 22.0;
    double listY = head.y + 6.0;
    for (const auto& [p, gof, name] : coils) {
        const Point q{c.x + 2.0 + p.x * r * 0.80, c.y + 2.0 + p.y * r * 0.92};
        const bool good = gof >= 0.98;
        const StatusSeverity severity = good ? StatusSeverity::Positive : StatusSeverity::AlarmMedium;
        const Color color = good ? (t.is_dark ? t.lime : t.positive) : t.alarm_medium;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(color, 46)));
        canvas.draw_ellipse(q, 12.0, 12.0);
        canvas.set_pen(Pen{t.surface, 1.5});
        canvas.set_brush(Brush::solid(color));
        if (good) {
            canvas.draw_ellipse(q, 7.5, 7.5);
        } else {
            const std::array<Point, 3> triangle = {Point{q.x, q.y - 9.5}, Point{q.x + 9.0, q.y + 6.5}, Point{q.x - 9.0, q.y + 6.5}};
            canvas.draw_polygon(triangle);
        }
        painter.text(Rect{q.x - 8.0, q.y - 8.0 + (good ? 0.0 : 1.5), 16.0, 16.0}, name, t.font(9.5, true), good && t.is_dark ? Color{14, 30, 8} : Color::white(),
                     Align::Center);
        if (listX + 90.0 < area.right()) {
            painter.status_mark({listX + 4.0, listY + 9.0}, 8.0, severity);
            painter.text(Rect{listX + 16.0, listY, 60.0, 18.0}, "Coil " + name, t.font(t.font_size - 0.5), t.muted_text);
            painter.text(Rect{listX + 16.0, listY, area.right() - listX - 34.0, 18.0}, format("%.3f", gof), t.mono_font(t.font_size - 0.5),
                         good ? t.text : (t.is_dark ? t.alarm_medium : t.warning), Align::Right | Align::VCenter);
            listY += 24.0;
        }
    }

    // Displacement over the last minute
    const Rect plot{area.x + 18.0, head.bottom() + 40.0, area.width - 36.0, area.bottom() - head.bottom() - 70.0};
    if (plot.width > 60.0 && plot.height > 30.0) {
        const double limit = 5.0;
        const double top = 6.0;
        const auto yOf = [&](double mm) {
            return plot.bottom() - mm / top * plot.height;
        };
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.alarm_medium, t.is_dark ? 26 : 30)));
        canvas.draw_rect(Rect{plot.x, plot.y, plot.width, yOf(limit) - plot.y});
        Pen dashed{with_alpha(t.alarm_medium, 200), 1.0};
        dashed.style = LineStyle::Dash;
        canvas.set_pen(dashed);
        canvas.draw_line({plot.x, yOf(limit)}, {plot.right(), yOf(limit)});
        painter.text(Rect{plot.right() - 120.0, plot.y - 18.0, 120.0, 14.0}, "5 mm limit", t.font(t.caption_font_size - 0.5), t.is_dark ? t.alarm_medium : t.warning,
                     Align::Right | Align::VCenter);
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({plot.x, plot.bottom() + 0.5}, {plot.right(), plot.bottom() + 0.5});
        std::vector<Point> line;
        constexpr int kPoints = 120;
        line.reserve(kPoints + 3);
        for (int k = 0; k <= kPoints; ++k) {
            const double tt = static_cast<double>(k) / kPoints;
            const double mm = 0.6 + 0.9 * tt + 0.35 * std::sin(tt * 19.0) + 0.2 * std::sin(tt * 47.0) + (tt > 0.7 ? 0.5 * (tt - 0.7) / 0.3 : 0.0);
            line.push_back({plot.x + plot.width * tt, yOf(mm)});
        }
        std::vector<Point> fill = line;
        fill.push_back({plot.right(), plot.bottom()});
        fill.push_back({plot.x, plot.bottom()});
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::linear_gradient({0.0, plot.y}, {0.0, plot.bottom()}, {{0.0, with_alpha(t.accent_foreground, 70)}, {1.0, with_alpha(t.accent_foreground, 0)}}));
        canvas.draw_polygon(fill);
        canvas.set_pen(round_pen(t.accent_foreground, 1.8));
        canvas.set_brush(Brush{});
        canvas.draw_polyline(line);
        canvas.set_pen(Pen{t.surface, 2.0});
        canvas.set_brush(Brush::solid(t.accent_foreground));
        canvas.draw_ellipse(line.back(), 4.0, 4.0);
        const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
        painter.text(Rect{plot.x, plot.bottom() + 6.0, 60.0, 14.0}, "-60 s", tickFont, t.subtle_text);
        painter.text(Rect{plot.right() - 60.0, plot.bottom() + 6.0, 60.0, 14.0}, "now", tickFont, t.subtle_text, Align::Right | Align::VCenter);
        painter.text(Rect{plot.x, plot.y - 18.0, 200.0, 14.0}, "Last minute", t.font(t.caption_font_size, true), t.muted_text);
    }
}

/** Log magnitude of the k-space of a slice, filled line by line up to the current line. */
std::shared_ptr<Image> kspace_image(const std::vector<float>& slice, int n, int acquired)
{
    // Separable DFT, centred
    std::vector<std::complex<double>> rows(static_cast<std::size_t>(n * n));
    const auto twiddle = [n](int k, int x) {
        const double angle = -2.0 * std::numbers::pi * static_cast<double>(k) * static_cast<double>(x) / n;
        return std::complex<double>(std::cos(angle), std::sin(angle));
    };
    std::vector<std::complex<double>> table(static_cast<std::size_t>(n * n));
    for (int k = 0; k < n; ++k) {
        for (int x = 0; x < n; ++x) {
            table[cell(x, k, n)] = twiddle(k, x) * ((x % 2 == 0) ? 1.0 : -1.0);
        }
    }
    for (int y = 0; y < n; ++y) {
        for (int k = 0; k < n; ++k) {
            std::complex<double> sum = 0.0;
            for (int x = 0; x < n; ++x) {
                sum += static_cast<double>(slice[cell(x, y, n)]) * table[cell(x, k, n)];
            }
            rows[cell(k, y, n)] = sum;
        }
    }
    std::vector<double> magnitude(static_cast<std::size_t>(n * n));
    double maximum = 1e-9;
    for (int k = 0; k < n; ++k) {
        for (int l = 0; l < n; ++l) {
            std::complex<double> sum = 0.0;
            for (int y = 0; y < n; ++y) {
                sum += rows[cell(k, y, n)] * table[cell(y, l, n)];
            }
            const double m = std::log1p(std::abs(sum));
            magnitude[cell(k, l, n)] = m;
            maximum = std::max(maximum, m);
        }
    }
    std::vector<double> sorted = magnitude;
    std::ranges::nth_element(sorted, sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2));
    const double median = sorted[sorted.size() / 2];
    auto image = std::make_shared<Image>(Image::transparent(n, n));
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const double v = std::pow(std::clamp((magnitude[cell(x, y, n)] - median) / (maximum - median), 0.0, 1.0), 0.8);
            Color color{};
            if (y < acquired) {
                const auto g = static_cast<std::uint8_t>(std::clamp(v * 255.0, 0.0, 255.0));
                // Ice-tinted grey
                color = Color{static_cast<std::uint8_t>(g * 0.86), static_cast<std::uint8_t>(g * 0.97), g, 255};
            } else {
                const auto g = static_cast<std::uint8_t>(std::clamp(v * 46.0, 0.0, 255.0));
                color = Color{g, g, static_cast<std::uint8_t>(std::min(255, g + 4)), 255};
            }
            image->set_pixel(x, y, color);
        }
    }
    return image;
}

std::shared_ptr<Image> grey_image(const std::vector<float>& slice, int n)
{
    auto image = std::make_shared<Image>(Image::transparent(n, n));
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const auto g = static_cast<std::uint8_t>(std::clamp(slice[cell(x, y, n)] * 255.0f, 0.f, 255.f));
            image->set_pixel(x, y, Color{g, g, g, 255});
        }
    }
    return image;
}

/** An image on a dark well with a caption, as scanner images are shown in every theme. */
void paint_image_well(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics, const std::shared_ptr<const Image>& image,
                      const std::vector<std::string>& corners, bool crosshair, int line)
{
    const ChromePainter painter(canvas, t, metrics);
    const Rect well = area.adjusted(10.0, 10.0, -10.0, -10.0);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(Color{8, 11, 15}));
    canvas.draw_rounded_rect(well, 8.0, 8.0);
    const double size = std::min(well.width, well.height) - 24.0;
    const Rect target{well.center().x - size / 2.0, well.center().y - size / 2.0, size, size};
    canvas.draw_image(target, image, true);
    if (line >= 0 && image) {
        const double y = target.y + target.height * (line + 0.5) / image->height;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.ice, 70)));
        canvas.draw_rect(Rect{target.x, y - 3.0, target.width, 6.0});
        canvas.set_brush(Brush::solid(t.ice));
        canvas.draw_rect(Rect{target.x, y - 0.75, target.width, 1.5});
    }
    if (crosshair) {
        Pen pen{with_alpha(t.lime, 160), 1.0};
        pen.style = LineStyle::Dash;
        canvas.set_pen(pen);
        canvas.draw_line({target.center().x, target.y + 8.0}, {target.center().x, target.bottom() - 8.0});
        canvas.draw_line({target.x + 8.0, target.center().y}, {target.right() - 8.0, target.center().y});
    }
    const Font font = t.mono_font(t.caption_font_size);
    const Color ink{196, 210, 224};
    for (std::size_t i = 0; i < corners.size() && i < 4; ++i) {
        const bool right = i % 2 == 1;
        const bool bottom = i >= 2;
        const Rect box{right ? well.right() - 230.0 : well.x + 12.0, bottom ? well.bottom() - 26.0 : well.y + 10.0, 218.0, 16.0};
        painter.text(box, corners[i], font, ink, (right ? Align::Right : Align::Left) | Align::VCenter);
    }
}

/** The closed loop of the MRI pipeline: sequence, scanner, reconstruction and EEG trigger, with latencies. */
void paint_closed_loop(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics)
{
    const ChromePainter painter(canvas, t, metrics);
    struct Stage
    {
        Icon icon;
        const char* name;
        const char* detail;
        const char* latency;
        StatusSeverity severity;
    };
    const std::array<Stage, 4> stages = {Stage{Icon::Activity, "Sequence", "EPI \xC2\xB7 TR 2.0 s", "2 ms", StatusSeverity::Positive},
                                         Stage{Icon::Magnet, "Bloch simulator", "blochsim://", "11 ms", StatusSeverity::Positive},
                                         Stage{Icon::Cube, "Reconstruction", "MRIReconstructionStream", "17 ms", StatusSeverity::Positive},
                                         Stage{Icon::Zap, "EEG trigger", "Alpha phase 0\xC2\xB0", "8 ms", StatusSeverity::Positive}};
    const double gap = 34.0;
    const double w = (area.width - 40.0 - gap * 3.0) / 4.0;
    const double h = 122.0;
    const double y = area.y + 26.0;
    for (std::size_t i = 0; i < stages.size(); ++i) {
        const Stage& s = stages[i];
        const Rect box{area.x + 20.0 + static_cast<double>(i) * (w + gap), y, w, h};
        //! [chrome_painter_usage]
        painter.surface(box, 10.0, t.surface, t.border, Theme::Elevation::Raised);
        const Rect badge{box.x + 12.0, box.y + 14.0, 30.0, 30.0};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.accent_subtle));
        canvas.draw_rounded_rect(badge, 8.0, 8.0);
        painter.icon(s.icon, badge.adjusted(7.0, 7.0, -7.0, -7.0), t.accent_foreground);
        const double cw = painter.chip_width(s.latency);
        painter.chip(Rect{box.right() - cw - 12.0, box.y + 18.0, cw, 20.0}, s.latency, s.severity);
        painter.text(Rect{box.x + 12.0, box.y + 54.0, box.width - 24.0, 18.0}, s.name, t.font(t.font_size, true), t.text);
        painter.text(Rect{box.x + 12.0, box.y + 74.0, box.width - 24.0, 16.0}, s.detail, t.font(t.caption_font_size), t.muted_text);
        //! [chrome_painter_usage]
        if (i + 1 < stages.size()) {
            const double ax = box.right() + 6.0;
            canvas.set_pen(round_pen(t.border_strong, 1.5));
            canvas.draw_line({ax, box.center().y}, {ax + gap - 12.0, box.center().y});
            const std::array<Point, 3> head = {Point{ax + gap - 17.0, box.center().y - 4.5}, Point{ax + gap - 12.0, box.center().y},
                                               Point{ax + gap - 17.0, box.center().y + 4.5}};
            canvas.draw_polyline(head);
        }
    }
    // Feedback from the trigger to the sequence
    const double left = area.x + 20.0 + w / 2.0;
    const double right = area.x + 20.0 + 3.0 * (w + gap) + w / 2.0;
    const double fy = y + h + 26.0;
    Pen feedback = round_pen(t.lime, 1.8);
    feedback.style = LineStyle::Dash;
    canvas.set_pen(feedback);
    canvas.set_brush(Brush{});
    const std::array<Point, 4> curve = {Point{right, y + h}, Point{right, fy + 6.0}, Point{left, fy + 6.0}, Point{left, y + h}};
    canvas.draw_bezier(curve);
    const std::array<Point, 3> arrow = {Point{left - 5.0, y + h + 7.0}, Point{left, y + h + 1.0}, Point{left + 5.0, y + h + 7.0}};
    canvas.set_pen(round_pen(t.lime, 1.8));
    canvas.draw_polyline(arrow);
    const std::string label = "Sequence feedback \xC2\xB7 slice re-planned for head motion";
    const Font font = t.font(t.caption_font_size + 0.5, true);
    const double lw = painter.text_width(font, label) + 20.0;
    const Rect pill{(left + right) / 2.0 - lw / 2.0, fy - 6.0, lw, 22.0};
    painter.surface(pill, 11.0, t.surface_raised, with_alpha(t.lime, 160), Theme::Elevation::Flat);
    painter.text(pill, label, font, t.is_dark ? t.lime : t.positive, Align::Center);

    // Latency budget
    const Rect budget{area.x + 20.0, fy + 42.0, area.width - 40.0, 10.0};
    if (budget.bottom() < area.bottom() - 20.0) {
        painter.text(Rect{budget.x, budget.y - 22.0, 300.0, 16.0}, "Loop latency  38 ms of 100 ms", t.font(t.caption_font_size + 0.5, true), t.text);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.is_dark ? t.border : t.separator));
        canvas.draw_rounded_rect(budget, 5.0, 5.0);
        const std::array<std::pair<double, Color>, 4> parts = {std::pair{2.0, t.accent_foreground}, std::pair{11.0, t.trace_color(Theme::TraceType::MEGMagnetometer)},
                                                               std::pair{17.0, t.trace_color(Theme::TraceType::EOG)}, std::pair{8.0, t.lime}};
        double x = budget.x;
        for (const auto& [ms, color] : parts) {
            const double pw = budget.width * ms / 100.0;
            canvas.set_brush(Brush::solid(color));
            canvas.draw_rect(Rect{x, budget.y, pw - 1.0, budget.height});
            x += pw;
        }
    }
}

/** fNIRS optodes on the head with the quality of each channel. */
void paint_optodes(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics)
{
    const ChromePainter painter(canvas, t, metrics);
    const double size = std::min(area.width - 40.0, area.height - 90.0);
    const Point c{area.x + area.width / 2.0, area.y + 36.0 + size / 2.0};
    const double r = size / 2.0;
    canvas.set_pen(round_pen(t.is_dark ? t.muted_text : t.border_strong, 1.5));
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_ellipse(c, r, r);
    const std::array<Point, 3> nose = {Point{c.x - r * 0.1, c.y - r * 0.995}, Point{c.x, c.y - r * 1.1}, Point{c.x + r * 0.1, c.y - r * 0.995}};
    canvas.set_brush(Brush{});
    canvas.draw_polyline(nose);
    // A grid of sources and detectors over both motor cortices
    std::vector<Point> sources;
    std::vector<Point> detectors;
    for (const double side : {-1.0, 1.0}) {
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                const Point p{c.x + side * r * (0.2 + 0.26 * col), c.y + r * (-0.34 + 0.3 * row)};
                if ((row + col) % 2 == 0) {
                    sources.push_back(p);
                } else {
                    detectors.push_back(p);
                }
            }
        }
    }
    int channel = 0;
    for (const Point& s : sources) {
        for (const Point& d : detectors) {
            const double distance = std::hypot(s.x - d.x, s.y - d.y);
            if (distance > r * 0.31) {
                continue;
            }
            const double quality = std::fmod(0.37 * channel + 0.91, 1.0);
            const Color color = quality > 0.2 ? (t.is_dark ? t.lime : t.positive) : (quality > 0.08 ? t.alarm_medium : t.alarm_high);
            canvas.set_pen(round_pen(with_alpha(color, 230), 4.0));
            canvas.draw_line(s, d);
            ++channel;
        }
    }
    const Font font = t.font(10.0, true);
    for (std::size_t i = 0; i < sources.size(); ++i) {
        canvas.set_pen(Pen{t.surface, 1.5});
        canvas.set_brush(Brush::solid(t.trace_color(Theme::TraceType::HbO)));
        canvas.draw_ellipse(sources[i], 11.0, 11.0);
        painter.text(Rect{sources[i].x - 9.0, sources[i].y - 8.0, 18.0, 16.0}, "S" + std::to_string(i + 1), font, Color::white(), Align::Center);
    }
    for (std::size_t i = 0; i < detectors.size(); ++i) {
        canvas.set_pen(Pen{t.surface, 1.5});
        canvas.set_brush(Brush::solid(t.trace_color(Theme::TraceType::HbR)));
        canvas.draw_rounded_rect(Rect{detectors[i].x - 10.5, detectors[i].y - 10.5, 21.0, 21.0}, 4.0, 4.0);
        painter.text(Rect{detectors[i].x - 9.0, detectors[i].y - 8.0, 18.0, 16.0}, "D" + std::to_string(i + 1), font, Color::white(), Align::Center);
    }
    // Legend
    double x = area.x + 16.0;
    const double y = area.bottom() - 28.0;
    for (const auto& [label, severity] : {std::pair{"SCI \xE2\x89\xA5 0.8", StatusSeverity::Positive}, std::pair{"0.5\xE2\x80\x93"
                                                                                                                 "0.8",
                                                                                                                 StatusSeverity::AlarmMedium},
                                          std::pair{"< 0.5", StatusSeverity::AlarmHigh}}) {
        const double w = painter.chip_width(label);
        painter.chip(Rect{x, y, w, 20.0}, label, severity);
        x += w + 8.0;
    }
}

/** HbO and HbR of a few channels over a block design. */
void paint_haemoglobin(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics)
{
    const ChromePainter painter(canvas, t, metrics);
    const Rect plot{area.x + 86.0, area.y + 54.0, area.width - 100.0, area.height - 84.0};
    const double seconds = 120.0;
    // Task blocks
    for (int stepIndex = 0; 10.0 + 30.0 * static_cast<double>(stepIndex) < seconds; ++stepIndex) {
        const double start = 10.0 + 30.0 * static_cast<double>(stepIndex);
        const double x0 = plot.x + plot.width * start / seconds;
        const double x1 = plot.x + plot.width * (start + 15.0) / seconds;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(t.ice, t.is_dark ? 22 : 60)));
        canvas.draw_rect(Rect{x0, plot.y, x1 - x0, plot.height});
        painter.text(Rect{x0 + 4.0, plot.bottom() - 16.0, 80.0, 14.0}, "Tapping", t.font(t.caption_font_size - 0.5, true), t.accent_foreground);
    }
    constexpr int kChannels = 6;
    const double row = plot.height / kChannels;
    const std::array<const char*, kChannels> names = {"S1\xE2\x80\x93"
                                                      "D1",
                                                      "S1\xE2\x80\x93"
                                                      "D2",
                                                      "S2\xE2\x80\x93"
                                                      "D2",
                                                      "S5\xE2\x80\x93"
                                                      "D4",
                                                      "S6\xE2\x80\x93"
                                                      "D5",
                                                      "S6\xE2\x80\x93"
                                                      "D6"};
    for (int k = 0; k < kChannels; ++k) {
        const double cy = plot.y + row * (k + 0.5);
        painter.text(Rect{area.x + 14.0, cy - 8.0, 70.0, 16.0}, names[static_cast<std::size_t>(k)], t.mono_font(t.caption_font_size), t.muted_text);
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({plot.x, cy + 0.5}, {plot.right(), cy + 0.5});
        for (const bool oxy : {true, false}) {
            std::vector<Point> line;
            constexpr int kPoints = 600;
            line.reserve(kPoints);
            for (int i = 0; i < kPoints; ++i) {
                const double time = seconds * i / kPoints;
                double response = 0.0;
                for (int stepIndex = 0; 10.0 + 30.0 * static_cast<double>(stepIndex) < seconds; ++stepIndex) {
                    const double start = 10.0 + 30.0 * static_cast<double>(stepIndex);
                    const double u = time - start;
                    if (u > 0.0) {
                        response += std::pow(u / 6.0, 2.0) * std::exp(-u / 6.0) * (u < 15.0 ? 1.0 : std::exp(-(u - 15.0) / 5.0));
                    }
                }
                const double cardiac = 0.06 * std::sin(2.0 * std::numbers::pi * 1.15 * time + k);
                const double mayer = 0.08 * std::sin(2.0 * std::numbers::pi * 0.1 * time + 0.5 * k);
                const double gain = (k == 3 || k == 4) ? 0.35 : 1.0;
                const double v = oxy ? gain * response * 0.9 + cardiac + mayer : -gain * response * 0.35 + 0.4 * cardiac + 0.5 * mayer;
                line.push_back({plot.x + plot.width * time / seconds, cy - v * row * 0.42});
            }
            canvas.set_pen(round_pen(t.trace_color(oxy ? Theme::TraceType::HbO : Theme::TraceType::HbR), 1.3));
            canvas.draw_polyline(line);
        }
    }
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    for (int s = 0; s <= 120; s += 20) {
        painter.text(Rect{plot.x + plot.width * s / seconds - 30.0, plot.bottom() + 8.0, 60.0, 14.0}, std::to_string(s) + " s", tickFont, t.subtle_text, Align::Center);
    }
    // Legend
    double x = area.x + 16.0;
    for (const auto& [label, type] : {std::pair{"HbO", Theme::TraceType::HbO}, std::pair{"HbR", Theme::TraceType::HbR}}) {
        canvas.set_pen(round_pen(t.trace_color(type), 2.0));
        canvas.draw_line({x, area.y + 24.0}, {x + 16.0, area.y + 24.0});
        painter.text(Rect{x + 22.0, area.y + 16.0, 50.0, 16.0}, label, t.font(t.caption_font_size, true), t.muted_text);
        x += 70.0;
    }
}

/** A block average of HbO and HbR with confidence bands. */
void paint_block_average(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics)
{
    const ChromePainter painter(canvas, t, metrics);
    const Rect plot{area.x + 50.0, area.y + 20.0, area.width - 66.0, area.height - 52.0};
    const auto xOf = [&](double s) {
        return plot.x + (s + 5.0) / 30.0 * plot.width;
    };
    const auto yOf = [&](double v) {
        return plot.center().y + 20.0 - v * plot.height * 0.4;
    };
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(with_alpha(t.ice, t.is_dark ? 22 : 60)));
    canvas.draw_rect(Rect{xOf(0.0), plot.y, xOf(15.0) - xOf(0.0), plot.height});
    canvas.set_pen(Pen{t.border_strong, 1.0});
    canvas.draw_line({plot.x, yOf(0.0)}, {plot.right(), yOf(0.0)});
    for (const bool oxy : {true, false}) {
        std::vector<Point> mean;
        std::vector<Point> band;
        std::vector<Point> lower;
        for (int i = 0; i <= 120; ++i) {
            const double s = -5.0 + 30.0 * i / 120.0;
            const double u = std::max(0.0, s);
            double response = std::pow(u / 6.0, 2.0) * std::exp(-u / 6.0) * (u < 15.0 ? 1.0 : std::exp(-(u - 15.0) / 5.0));
            response = oxy ? response * 0.95 : -response * 0.36;
            const double spread = 0.05 + 0.08 * std::abs(response);
            mean.push_back({xOf(s), yOf(response)});
            band.push_back({xOf(s), yOf(response + spread)});
            lower.push_back({xOf(s), yOf(response - spread)});
        }
        band.insert(band.end(), lower.rbegin(), lower.rend());
        const Color color = t.trace_color(oxy ? Theme::TraceType::HbO : Theme::TraceType::HbR);
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(with_alpha(color, 46)));
        canvas.draw_polygon(band);
        canvas.set_brush(Brush{});
        canvas.set_pen(round_pen(color, 2.0));
        canvas.draw_polyline(mean);
    }
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    for (int s = 0; s <= 25; s += 5) {
        painter.text(Rect{xOf(s) - 30.0, plot.bottom() + 6.0, 60.0, 14.0}, std::to_string(s) + " s", tickFont, t.subtle_text, Align::Center);
    }
    painter.text(Rect{area.x + 10.0, area.y + 4.0, 160.0, 14.0}, "\xCE\xBCM", tickFont, t.subtle_text);
}

/** Electrodes of a 32-channel cap with their impedances. */
void paint_impedances(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics)
{
    const ChromePainter painter(canvas, t, metrics);
    const double size = std::min({area.width - 80.0, area.height - 130.0, 620.0});
    const Point c{area.x + area.width / 2.0, area.y + 50.0 + (area.height - 110.0) / 2.0};
    const double r = size / 2.0;
    canvas.set_pen(round_pen(t.is_dark ? t.muted_text : t.border_strong, 1.5));
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_ellipse(c, r, r);
    const std::array<Point, 3> nose = {Point{c.x - r * 0.1, c.y - r * 0.995}, Point{c.x, c.y - r * 1.1}, Point{c.x + r * 0.1, c.y - r * 0.995}};
    canvas.set_brush(Brush{});
    canvas.draw_polyline(nose);
    for (const double side : {-1.0, 1.0}) {
        const std::array<Point, 4> ear = {Point{c.x + side * r * 0.995, c.y - r * 0.12}, Point{c.x + side * r * 1.07, c.y - r * 0.16},
                                          Point{c.x + side * r * 1.07, c.y + r * 0.16}, Point{c.x + side * r * 0.995, c.y + r * 0.12}};
        canvas.draw_bezier(ear);
    }
    struct Electrode
    {
        const char* name;
        double x;
        double y;
        double kohm;
    };
    const std::array<Electrode, 32> electrodes = {
        Electrode{"Fp1", -0.3, -0.85, 4.2}, Electrode{"Fp2", 0.3, -0.85, 3.8}, Electrode{"F7", -0.72, -0.5, 6.1}, Electrode{"F3", -0.38, -0.46, 2.9},
        Electrode{"Fz", 0.0, -0.44, 3.1}, Electrode{"F4", 0.38, -0.46, 3.4}, Electrode{"F8", 0.72, -0.5, 5.2}, Electrode{"FC5", -0.58, -0.22, 7.9},
        Electrode{"FC1", -0.2, -0.22, 2.4}, Electrode{"FC2", 0.2, -0.22, 2.2}, Electrode{"FC6", 0.58, -0.22, 8.8}, Electrode{"T7", -0.88, 0.0, 14.6},
        Electrode{"C3", -0.44, 0.0, 3.6}, Electrode{"Cz", 0.0, 0.0, 1.9}, Electrode{"C4", 0.44, 0.0, 4.1}, Electrode{"T8", 0.88, 0.0, 9.4},
        Electrode{"TP9", -0.92, 0.3, 24.0}, Electrode{"CP5", -0.58, 0.22, 6.6}, Electrode{"CP1", -0.2, 0.22, 2.7}, Electrode{"CP2", 0.2, 0.22, 3.0},
        Electrode{"CP6", 0.58, 0.22, 5.7}, Electrode{"TP10", 0.92, 0.3, 11.2}, Electrode{"P7", -0.72, 0.5, 5.9}, Electrode{"P3", -0.38, 0.46, 3.3},
        Electrode{"Pz", 0.0, 0.44, 2.6}, Electrode{"P4", 0.38, 0.46, 3.9}, Electrode{"P8", 0.72, 0.5, 6.3}, Electrode{"PO9", -0.5, 0.74, 8.1},
        Electrode{"O1", -0.3, 0.85, 4.4}, Electrode{"Oz", 0.0, 0.88, 4.0}, Electrode{"O2", 0.3, 0.85, 4.7}, Electrode{"PO10", 0.5, 0.74, 7.4}};
    const Font font = t.font(9.5, true);
    const Font value = t.mono_font(8.5);
    for (const Electrode& e : electrodes) {
        const Point p{c.x + e.x * r * 0.9, c.y + e.y * r * 0.9};
        const StatusSeverity severity = e.kohm < 10.0 ? StatusSeverity::Positive : (e.kohm < 20.0 ? StatusSeverity::AlarmMedium : StatusSeverity::AlarmHigh);
        const Color color = severity == StatusSeverity::Positive ? (t.is_dark ? t.lime : t.positive) : severity_color(t, severity);
        canvas.set_pen(Pen{t.surface, 2.0});
        canvas.set_brush(Brush::solid(color));
        canvas.draw_ellipse(p, 18.0, 18.0);
        const Color ink = severity == StatusSeverity::AlarmMedium || (t.is_dark && severity == StatusSeverity::Positive) ? Color{20, 24, 10} : Color::white();
        painter.text(Rect{p.x - 16.0, p.y - 10.0, 32.0, 12.0}, e.name, font, ink, Align::Center);
        painter.text(Rect{p.x - 16.0, p.y + 1.0, 32.0, 11.0}, format("%.0f", e.kohm), value, with_alpha(ink, 210), Align::Center);
    }
    double x = area.x + 16.0;
    const double y = area.bottom() - 30.0;
    for (const auto& [label, severity] : {std::pair{"< 10 k\xCE\xA9", StatusSeverity::Positive}, std::pair{"10\xE2\x80\x93"
                                                                                                           "20 k\xCE\xA9",
                                                                                                           StatusSeverity::AlarmMedium},
                                          std::pair{"> 20 k\xCE\xA9", StatusSeverity::AlarmHigh}}) {
        const double w = painter.chip_width(label);
        painter.chip(Rect{x, y, w, 20.0}, label, severity);
        x += w + 8.0;
    }
}

/** The device presets of the side panel. */
void paint_presets(Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics)
{
    const ChromePainter painter(canvas, t, metrics);
    struct Preset
    {
        Icon icon;
        const char* name;
        const char* detail;
        StatusSeverity status;
        bool selected;
    };
    const std::array<std::pair<const char*, std::vector<Preset>>, 3> groups = {
        std::pair{"Amplifiers",
                  std::vector<Preset>{Preset{Icon::Plug, "BrainAmp DC", "Brain Products \xC2\xB7 USB", StatusSeverity::Positive, true},
                                      Preset{Icon::Plug, "g.USBamp", "g.tec \xC2\xB7 not connected", StatusSeverity::Neutral, false},
                                      Preset{Icon::Plug, "eego sports", "ANT Neuro \xC2\xB7 Wi-Fi", StatusSeverity::Neutral, false},
                                      Preset{Icon::Plug, "TMSi Refa", "TMSi \xC2\xB7 fibre", StatusSeverity::Neutral, false}}},
        std::pair{"MEG", std::vector<Preset>{Preset{Icon::Head, "MEGIN TRIUX / Vectorview", "DACQ on sinuhe.local", StatusSeverity::Info, false}, Preset{Icon::Head, "BabyMEG", "Not reachable", StatusSeverity::Warning, false}, Preset{Icon::Monitor, "Remote mne_rt_server", "rtserver://", StatusSeverity::Neutral, false}}},
        std::pair{"Streams and files",
                  std::vector<Preset>{Preset{Icon::Play, "Replay FIFF file", "sample_audvis_raw.fif", StatusSeverity::Neutral, false},
                                      Preset{Icon::Activity, "Lab Streaming Layer", "3 streams found", StatusSeverity::Info, false},
                                      Preset{Icon::Sparkle, "Synthetic signal", "synthetic://", StatusSeverity::Neutral, false}}}};
    // Search field
    const Rect search{area.x + 14.0, area.y + 12.0, area.width - 28.0, 32.0};
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.draw_rounded_rect(search.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
    painter.icon(Icon::Search, Rect{search.x + 10.0, search.center().y - 7.5, 15.0, 15.0}, t.muted_text);
    painter.text(Rect{search.x + 32.0, search.y, search.width - 40.0, search.height}, "Filter devices", t.font(t.font_size), t.subtle_text);
    double y = search.bottom() + 14.0;
    for (const auto& [group, presets] : groups) {
        painter.text(Rect{area.x + 18.0, y, area.width - 36.0, 18.0}, group, t.font(t.caption_font_size, true), t.subtle_text);
        y += 22.0;
        for (const Preset& p : presets) {
            const Rect row{area.x + 8.0, y, area.width - 16.0, 50.0};
            if (p.selected) {
                canvas.set_pen(Pen{with_alpha(t.accent_foreground, 90), 1.0});
                canvas.set_brush(Brush::solid(t.accent_subtle));
                canvas.draw_rounded_rect(row.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
            }
            const Rect icon{row.x + 10.0, row.center().y - 15.0, 30.0, 30.0};
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(p.selected ? t.accent : t.surface_sunken));
            canvas.draw_rounded_rect(icon, 8.0, 8.0);
            painter.icon(p.icon, icon.adjusted(7.0, 7.0, -7.0, -7.0), p.selected ? t.accent_text : t.muted_text);
            painter.text(Rect{icon.right() + 10.0, row.y + 8.0, row.width - 80.0, 18.0}, p.name, t.font(t.font_size, true), t.text);
            painter.text(Rect{icon.right() + 10.0, row.y + 26.0, row.width - 80.0, 16.0}, p.detail, t.font(t.caption_font_size + 0.5), t.muted_text);
            if (p.status != StatusSeverity::Neutral) {
                painter.status_mark({row.right() - 16.0, row.center().y}, 8.0, p.status);
            }
            y += 52.0;
        }
        y += 10.0;
    }
}

//=============================================================================================================
// Screens
//=============================================================================================================

std::vector<RailEntry> scan_rail()
{
    return {RailEntry{"sources", Icon::Plug, "Sources", 0, false}, RailEntry{"pipeline", Icon::Pipeline, "Pipeline", 0, false},
            RailEntry{"events", Icon::Flag, "Events", 0, false}, RailEntry{"notes", Icon::Notes, "Notes", 0, false},
            RailEntry{"protocol", Icon::Protocol, "Protocol", 0, false}, RailEntry{"help", Icon::Help, "Help", 0, true},
            RailEntry{"settings", Icon::Sliders, "Settings", 0, true}};
}

std::vector<WorkflowStep> steps(int current)
{
    const std::array<std::pair<const char*, const char*>, 5> names = {std::pair{"session", "Session"}, std::pair{"devices", "Devices"},
                                                                      std::pair{"check", "Check"}, std::pair{"record", "Record"}, std::pair{"review", "Review"}};
    std::vector<WorkflowStep> result;
    for (int i = 0; i < 5; ++i) {
        WorkflowStep step;
        step.id = names[static_cast<std::size_t>(i)].first;
        step.label = names[static_cast<std::size_t>(i)].second;
        step.state = i < current ? WorkflowStep::State::Done : (i == current ? WorkflowStep::State::Current : WorkflowStep::State::Upcoming);
        result.push_back(step);
    }
    return result;
}

std::vector<PaletteEntry> scan_commands()
{
    const auto entry = [](std::string id, std::string label, std::string group, std::string shortcut, std::string description, Icon icon, bool enabled = true) {
        PaletteEntry e;
        e.id = std::move(id);
        e.label = std::move(label);
        e.group = std::move(group);
        e.shortcut = std::move(shortcut);
        e.description = std::move(description);
        e.icon = icon;
        e.enabled = enabled;
        return e;
    };
    return {entry("record.start", "Start recording", "Recording", "Ctrl+R", "Write to sub-07_run-03.fif", Icon::Record),
            entry("record.pause", "Pause recording", "Recording", "Ctrl+P", "", Icon::Pause),
            entry("record.stop", "Stop recording\xE2\x80\xA6", "Recording", "Ctrl+Shift+R", "Asks for confirmation", Icon::Stop),
            entry("marker.add", "Add event marker", "Events", "M", "At the current time", Icon::Flag),
            entry("averaging.reset", "Reset averages", "Averaging", "", "Starts the running averages again", Icon::Refresh),
            entry("averaging.show", "Show averaging settings", "Averaging", "", "Baseline, rejection, trigger channel", Icon::Sliders),
            entry("view.add_average_layout", "Add view: Averages on the sensor layout", "Views", "", "", Icon::Grid),
            entry("view.add_butterfly", "Add view: Butterfly", "Views", "", "", Icon::Activity),
            entry("view.add_spectrum", "Add view: Spectrum", "Views", "", "", Icon::Wave),
            entry("hpi.fit", "Fit head position now", "Head position", "Ctrl+H", "Continuous HPI \xC2\xB7 5 coils", Icon::Head),
            entry("hpi.reference", "Use current head position as reference", "Head position", "", "", Icon::Target),
            entry("filter.toggle", "Toggle display filter", "Display", "F", "1\xE2\x80\x93"
                                                                            "40 Hz",
                  Icon::Filter),
            entry("theme.dark", "Switch to Recording Dark", "Display", "", "Low glare for dim rooms", Icon::Moon),
            entry("layout.reset", "Reset layout", "Display", "", "MEG/EEG layout", Icon::Grid),
            entry("device.impedance", "Measure impedances", "Devices", "", "Not available while recording", Icon::Plug, false),
            entry("agent.grant", "Allow agent to act in this session\xE2\x80\xA6", "Automation", "", "Observe-only by default", Icon::Sparkle)};
}

ControlDescription control(std::string id, ControlDescription::Kind kind, std::string label, std::string group)
{
    //! [control_description_usage]
    // A device control or node parameter, described once; the panel draws the matching control for its kind
    ControlDescription c;
    c.id = std::move(id);
    c.kind = kind;
    c.label = std::move(label);
    c.group = std::move(group);
    //! [control_description_usage]
    return c;
}

ControlDescription number(std::string id, std::string label, std::string group, double value, double minimum, double maximum, double step, int decimals,
                          std::string unit)
{
    ControlDescription c = control(std::move(id), decimals == 0 ? ControlDescription::Kind::Int : ControlDescription::Kind::Double, std::move(label), std::move(group));
    c.value = decimals == 0 ? SettingValue(static_cast<int>(std::lround(value))) : SettingValue(value);
    c.minimum = minimum;
    c.maximum = maximum;
    c.step = step;
    c.decimals = decimals;
    c.unit = std::move(unit);
    return c;
}

ControlDescription choice(std::string id, std::string label, std::string group, const std::vector<std::string>& options, std::size_t selected)
{
    ControlDescription c = control(std::move(id), ControlDescription::Kind::Choice, std::move(label), std::move(group));
    for (const std::string& option : options) {
        c.choices.push_back(SettingChoice{option, option});
    }
    c.value = options[selected];
    return c;
}

ControlDescription status(std::string id, std::string label, std::string group, std::string text, SettingField::Tone tone)
{
    ControlDescription c = control(std::move(id), ControlDescription::Kind::Status, std::move(label), std::move(group));
    c.value = std::move(text);
    c.severity = tone;
    return c;
}

ControlDescription toggle(std::string id, std::string label, std::string group, bool on)
{
    ControlDescription c = control(std::move(id), ControlDescription::Kind::Bool, std::move(label), std::move(group));
    c.value = on;
    return c;
}

/** Everything a screen owns; the members outlive the shell, which is destroyed first. */
class Screens : public ScanScreen
{
public:
    Screens(Screen screen, const Theme& theme, const ScreenData& data, bool live)
    : m_theme(theme)
    , m_data(data)
    , m_live(live)
    , m_workspace(theme)
    , m_shell(m_workspace, theme)
    {
        m_shell.set_identity("MNE Scan", "sub-07  \xC2\xB7  M, 34 y", "Auditory oddball  \xC2\xB7  run 2 of 4");
        m_shell.set_rail(scan_rail());
        //! [command_palette_usage]
        m_shell.palette().set_entries(scan_commands());
        // Recently used commands come first
        for (const char* id : {"hpi.fit", "record.start", "averaging.show"}) {
            m_shell.palette().note_used(id);
        }
        //! [command_palette_usage]
        switch (screen) {
            case Screen::Welcome:
                build_welcome();
                break;
            case Screen::Devices:
                build_devices();
                break;
            case Screen::Record:
                build_record();
                break;
            case Screen::Palette:
                build_record();
                m_shell.open_palette();
                for (const char32_t c : U"ave") {
                    if (c != 0) {
                        KeyEvent key;
                        key.key = Key::Character;
                        key.character = c;
                        m_shell.handle_key(key);
                    }
                }
                break;
            case Screen::MRI:
                build_mri();
                break;
            case Screen::FNIRS:
                build_fnirs();
                break;
        }
    }

    WorkbenchShell& shell() override
    {
        return m_shell;
    }

    void advance(std::int64_t now_ms) override
    {
        if (m_start < 0) {
            m_start = now_ms;
        }
        if (m_liveTraces) {
            stream(now_ms - m_start);
        }
        if (m_recording) {
            const std::int64_t elapsed = 754000 + (now_ms - m_start);
            if (elapsed / 1000 != m_lastSecond) {
                m_lastSecond = elapsed / 1000;
                m_shell.set_recording(RecordingState::Recording, elapsed, "run-02.fif");
            }
        }
    }

private:
    /** The raw data as a live trace view: the channels of the raw tile, their samples streamed in a loop. */
    RenderSurfaceClient& live_traces()
    {
        const TraceSet& set = m_data.meg;
        std::vector<TraceBuffer::ChannelSpec> specs;
        specs.reserve(set.channels.size());
        for (const TraceChannel& channel : set.channels) {
            TraceBuffer::ChannelSpec spec;
            spec.name = channel.name;
            spec.type_label = channel.type == Theme::TraceType::EEG ? "EEG" : channel.type == Theme::TraceType::EOG ? "EOG"
                : channel.type == Theme::TraceType::Stimulus                                                        ? "STIM"
                                                                                                                    : "MEG";
            spec.color = m_theme.trace_color(channel.type);
            spec.default_scale = static_cast<float>(channel.scale > 0.0 ? channel.scale : 1.0);
            spec.bad = channel.bad;
            specs.push_back(std::move(spec));
        }
        m_liveBuffer = std::make_unique<TraceBuffer>();
        m_liveBuffer->set_channels(std::move(specs));
        m_liveBuffer->set_sample_rate(static_cast<float>(set.sfreq));
        m_liveBuffer->set_capacity(30 * static_cast<int>(set.sfreq));
        m_liveTraces = std::make_unique<TraceViewClient>();
        m_liveTraces->style().background = m_theme.surface;
        TraceView& view = m_liveTraces->view();
        view.set_sfreq(set.sfreq);
        view.set_first_file_sample(0);
        view.set_visible_channel_count(static_cast<int>(set.channels.size()));
        view.set_samples_per_pixel(5.0);
        m_streamed = static_cast<int>(10.0 * set.sfreq);
        m_liveBuffer->set_data(samples(0, m_streamed), 0);
        m_liveTraces->set_source(m_liveBuffer.get());
        return *m_liveTraces;
    }

    /** Samples [first, first + count) of the raw tile's channels, repeating the recorded stretch. */
    Eigen::MatrixXd samples(int first, int count) const
    {
        const TraceSet& set = m_data.meg;
        Eigen::MatrixXd block(static_cast<Eigen::Index>(set.channels.size()), count);
        for (std::size_t c = 0; c < set.channels.size(); ++c) {
            const std::vector<float>& recorded = set.channels[c].samples;
            for (int s = 0; s < count; ++s) {
                const std::size_t at = recorded.empty() ? 0 : static_cast<std::size_t>(first + s) % recorded.size();
                block(static_cast<Eigen::Index>(c), s) = recorded.empty() ? 0.0 : recorded[at];
            }
        }
        return block;
    }

    /** Appends what arrived after @p elapsed_ms of streaming and follows the end. */
    void stream(std::int64_t elapsed_ms)
    {
        const double sfreq = m_data.meg.sfreq;
        const int due = static_cast<int>(10.0 * sfreq) + static_cast<int>(static_cast<double>(elapsed_ms) * sfreq / 1000.0);
        if (due <= m_streamed) {
            return;
        }
        const int count = std::min(due - m_streamed, static_cast<int>(sfreq));
        m_liveBuffer->append_data(samples(m_streamed, count));
        m_streamed += count;
        m_liveTraces->data_changed();
        TraceView& view = m_liveTraces->view();
        view.set_scroll_sample(std::max(0.0, m_streamed - view.view_width() * view.samples_per_pixel()));
    }

    PaintedView& painted(PaintedView::Paint paint)
    {
        m_views.push_back(std::make_unique<PaintedView>(m_theme, std::move(paint)));
        return *m_views.back();
    }

    FormView& form_view(SettingsForm& form, bool inInspector)
    {
        // In the inspector the panel lies on the inspector's surface, in a tile on a light well
        Theme theme = m_theme;
        theme.background = inInspector ? m_theme.surface : m_theme.surface_sunken;
        theme.padding = inInspector ? 12.0 : m_theme.padding;
        m_formViews.push_back(std::make_unique<FormView>(form, theme));
        return *m_formViews.back();
    }

    SettingsForm& new_form(std::string title = {})
    {
        m_forms.push_back(std::make_unique<SettingsForm>(std::move(title)));
        return *m_forms.back();
    }

    static WorkbenchTile tile(std::string id, std::string title, std::string badge, Icon icon, RenderSurfaceClient& client)
    {
        WorkbenchTile t;
        t.id = std::move(id);
        t.title = std::move(title);
        t.badge = std::move(badge);
        t.icon = icon;
        t.client = &client;
        return t;
    }

    static QuickControl quick(std::string id, QuickControl::Kind kind, std::string label, std::optional<Icon> icon = std::nullopt)
    {
        QuickControl q;
        q.id = std::move(id);
        q.kind = kind;
        q.label = std::move(label);
        q.icon = icon;
        return q;
    }

    void common_status(const std::string& service, const std::string& project_file)
    {
        std::vector<StatusItem> items;
        StatusItem connection;
        connection.id = "service";
        connection.text = service;
        connection.severity = StatusSeverity::Positive;
        items.push_back(connection);
        StatusItem project;
        project.id = "project";
        project.text = project_file;
        project.icon = Icon::Folder;
        items.push_back(project);
        StatusItem theme;
        theme.id = "theme";
        theme.text = m_theme.name;
        theme.icon = m_theme.is_dark ? Icon::Moon : Icon::Sun;
        theme.right = true;
        items.push_back(theme);
        for (const auto& [id, text] : {std::pair{"latency", "Latency 12 ms"}, std::pair{"buffer", "Buffer 0.21 s"}, std::pair{"cpu", "CPU 23 %"}}) {
            StatusItem item;
            item.id = id;
            item.text = text;
            item.mono = true;
            item.right = true;
            items.push_back(item);
        }
        m_shell.set_status(std::move(items));
    }

    void build_welcome()
    {
        m_shell.set_identity("MNE Scan", "", "");
        m_shell.set_steps(steps(0));
        m_shell.set_record_enabled(false);
        WelcomeContent welcome;
        welcome.title = "Welcome to MNE Scan";
        welcome.subtitle = "Start a session from a preset or a recent setup. Acquisition runs as a service, so the window can close without stopping a recording.";
        const auto preset = [](std::string id, std::string title, std::string description, Icon icon, bool primary, std::string action) {
            PresetCard card;
            card.id = std::move(id);
            card.title = std::move(title);
            card.description = std::move(description);
            card.icon = icon;
            card.primary = primary;
            card.action_label = std::move(action);
            return card;
        };
        welcome.presets = {preset("replay", "Replay sample data", "Stream the MNE sample recording (MEG and EEG, auditory and visual stimuli) through the full pipeline.",
                                  Icon::Play, true, "Start replay"),
                           preset("connect", "Connect device", "Choose an amplifier or MEG system. Scan finds devices on the network, USB and LSL.", Icon::Plug, false,
                                  "Choose device"),
                           preset("megin", "MEGIN TRIUX / Vectorview", "Connect to the DACQ of the acquisition workstation, with HPI and MaxShield.", Icon::Head,
                                  false, "Connect"),
                           preset("project", "Open project", "Open an MNA project with its setups, presets and workspace.", Icon::Folder, false, "Open\xE2\x80\xA6")};
        const auto recent = [](std::string id, std::string title, std::string subtitle, std::vector<std::string> tags, std::string when, Icon icon) {
            RecentSetup setup;
            setup.id = std::move(id);
            setup.title = std::move(title);
            setup.subtitle = std::move(subtitle);
            setup.tags = std::move(tags);
            setup.when = std::move(when);
            setup.icon = icon;
            return setup;
        };
        welcome.recent = {recent("oddball", "Auditory oddball", "TRIUX \xC2\xB7 averaging + HPI", {"MEG", "EEG"}, "Today, 09:12", Icon::Head),
                          recent("nfb", "Alpha neurofeedback", "BrainAmp DC \xC2\xB7 32 ch", {"EEG"}, "Yesterday", Icon::Activity),
                          recent("rtfmri", "Closed-loop rt-fMRI", "Bloch simulator + EEG trigger", {"MRI", "EEG"}, "Tue, 16:40", Icon::Magnet),
                          recent("tapping", "Finger tapping", "NIRx \xC2\xB7 16 \xC3\x97 16 optodes", {"fNIRS"}, "Mon, 11:05", Icon::Droplet)};
        welcome.footer = "Every action is also in the command palette";
        m_shell.set_welcome(std::move(welcome));
        std::vector<StatusItem> items;
        StatusItem service;
        service.id = "service";
        service.text = "Acquisition service ready";
        service.severity = StatusSeverity::Positive;
        items.push_back(service);
        StatusItem version;
        version.id = "version";
        version.text = "MNE Scan 3.0.0";
        version.right = true;
        items.push_back(version);
        StatusItem theme;
        theme.id = "theme";
        theme.text = m_theme.name;
        theme.icon = m_theme.is_dark ? Icon::Moon : Icon::Sun;
        theme.right = true;
        items.push_back(theme);
        m_shell.set_status(std::move(items));
    }

    void build_devices()
    {
        m_shell.set_steps(steps(1));
        m_shell.set_rail(scan_rail(), "sources");
        m_shell.set_side_panel("Devices", &painted(paint_presets), false);
        std::vector<HealthIndicator> health = {HealthIndicator{"device", "BrainAmp", "connected", StatusSeverity::Positive, ""},
                                               HealthIndicator{"impedance", "Impedance", "29/32 ok", StatusSeverity::Warning, ""}};
        m_shell.set_health(std::move(health));

        SettingsForm& form = new_form();
        const std::vector<ControlDescription> controls = {
            choice("rate", "Sampling rate", "Acquisition", {"1 kHz", "2.5 kHz", "5 kHz"}, 2),
            choice("resolution", "Resolution", "Acquisition", {"0.1 \xCE\xBCV", "0.5 \xCE\xBCV", "10 \xCE\xBCV", "152.6 \xCE\xBCV"}, 0),
            choice("lowcut", "Low cutoff", "Acquisition", {"DC", "10 s", "1 s", "0.3 s", "0.1 s"}, 0),
            number("channels", "Channels", "Acquisition", 32, 1, 64, 1, 0, "ch"),
            toggle("dc", "DC offset correction", "Acquisition", true),
            number("threshold", "Impedance threshold", "Impedance", 10.0, 5.0, 50.0, 1.0, 0, "k\xCE\xA9"),
            status("impedances", "Electrodes", "Impedance", "29 of 32 below threshold", SettingField::Tone::Warning),
            status("ground", "Ground", "Impedance", "2.1 k\xCE\xA9", SettingField::Tone::Positive),
            control("measure", ControlDescription::Kind::Command, "Measure impedances", "Impedance"),
            status("connection", "Connection", "Device", "USB 2.0 \xC2\xB7 firmware 1.24", SettingField::Tone::Positive),
            status("battery", "Battery", "Device", "86 %", SettingField::Tone::Positive),
        };
        add_controls(form, controls);
        ControlDescription trigger = toggle("trigger", "Trigger input", "Device", true);
        trigger.enabled = false;
        trigger.description = "Not available while impedances are measured";
        add_controls(form, std::span<const ControlDescription>(&trigger, 1));
        FormView& panel = form_view(form, false);

        WorkbenchTile device = tile("device", "BrainAmp DC", "32 ch \xC2\xB7 5 kHz", Icon::Plug, panel);
        device.status = StatusSeverity::Positive;
        device.status_text = "Connected";
        device.closable = false;
        m_workspace.add_tile(device);
        WorkbenchTile impedance = tile("impedance", "Impedances", "actiCAP 32", Icon::Target, painted(paint_impedances));
        impedance.view_kinds = {"Head", "List"};
        impedance.status = StatusSeverity::Warning;
        impedance.status_text = "3 high";
        QuickControl live = quick("live", QuickControl::Kind::Toggle, "Live", Icon::Refresh);
        live.on = true;
        impedance.quick_controls = {live};
        m_workspace.add_tile(impedance, "device", DockSide::Right);
        common_status("Acquisition service \xC2\xB7 pid 41213", "oddball-study.mna");
        ToastMessage toast;
        toast.id = "connected";
        toast.title = "BrainAmp DC connected";
        toast.message = "32 channels at 5 kHz. Measure impedances before you start.";
        toast.severity = StatusSeverity::Positive;
        m_shell.show_toast(toast);
    }

    void build_record()
    {
        m_recording = true;
        m_shell.set_steps(steps(3));
        m_shell.set_recording(RecordingState::Recording, 754000, "run-02.fif");
        m_shell.set_health({HealthIndicator{"data", "Data", "600 Hz", StatusSeverity::Positive, "Acquisition at 600.6 Hz, no dropped buffers"},
                            HealthIndicator{"hpi", "HPI", "1.8 mm", StatusSeverity::Positive, "Head 1.8 mm from the initial position"},
                            HealthIndicator{"disk", "Disk", "412 GB", StatusSeverity::Positive, "6 h of recording left"}});

        // Raw data
        RenderSurfaceClient& raw = m_live ? live_traces() : painted([this](Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics) {
            paint_traces(canvas, area, t, metrics, m_data.meg, 0.86, true, {{std::tuple{6.1, 6.6, std::string("Blink")}}});
        });
        //! [tile_workspace_usage]
        WorkbenchTile rawTile = tile("raw", "Raw data", "MEG 306 \xC2\xB7 EEG 60 \xC2\xB7 600 Hz", Icon::Wave, raw);
        rawTile.view_kinds = {"Traces", "Spectrum"};
        rawTile.status = StatusSeverity::Positive;
        rawTile.status_text = "Live";
        QuickControl scale = quick("scale", QuickControl::Kind::Stepper, "Scale");
        scale.value = "60 fT/cm";
        QuickControl window = quick("window", QuickControl::Kind::Stepper, "Window");
        window.value = "10 s";
        QuickControl filter = quick("filter", QuickControl::Kind::Toggle, "1\xE2\x80\x93"
                                                                          "40 Hz",
                                    Icon::Filter);
        filter.on = true;
        QuickControl ssp = quick("ssp", QuickControl::Kind::Toggle, "SSP", Icon::Layers);
        ssp.on = true;
        rawTile.quick_controls = {scale, window, filter, ssp};
        rawTile.closable = false;
        m_workspace.add_tile(rawTile);

        // Evoked responses
        PaintedView& butterfly = painted([this](Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics) {
            paint_butterfly(canvas, area, t, metrics, m_data.evoked);
        });
        WorkbenchTile evoked = tile("evoked", "Evoked \xC2\xB7 Auditory left", std::to_string(m_data.evoked.nave) + " averages", Icon::Activity, butterfly);
        evoked.view_kinds = {"Butterfly", "Layout"};
        QuickControl sensors = quick("sensors", QuickControl::Kind::Choice, "Sensors");
        sensors.options = {"Grad", "Mag", "EEG"};
        evoked.quick_controls = {sensors};
        m_workspace.add_tile(evoked, "raw", DockSide::Right);
        //! [tile_workspace_usage]
        PaintedView& spectrum = painted([](Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics) {
            ChromePainter(canvas, t, metrics).text(area, "Spectrum", t.font(t.font_size), t.subtle_text, Align::Center);
        });
        WorkbenchTile deviant = tile("deviant", "Deviant", "61 averages", Icon::Activity, spectrum);
        m_workspace.add_tile(deviant, "evoked", DockSide::Center);
        m_workspace.focus_tile("evoked");

        PaintedView& topo = painted([this](Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics) {
            paint_topomap(canvas, area, t, metrics, m_data.evoked);
        });
        WorkbenchTile topoTile = tile("topo", "Topography", "N100m \xC2\xB7 magnetometers", Icon::Topomap, topo);
        m_workspace.add_tile(topoTile, "evoked", DockSide::Bottom);
        PaintedView& hpi = painted(paint_head_position);
        WorkbenchTile hpiTile = tile("hpi", "Head position", "cHPI \xC2\xB7 5 coils", Icon::Head, hpi);
        hpiTile.status = StatusSeverity::Positive;
        hpiTile.status_text = "Within limit";
        m_workspace.add_tile(hpiTile, "topo", DockSide::Right);

        // Inspector: the recording, the averaging node's parameters as generated controls, signal quality
        SettingsForm& averaging = new_form();
        const std::vector<ControlDescription> parameters = {choice("mode", "Mode", "", {"Running", "Cumulative"}, 0),
                                                            choice("trigger", "Trigger channel", "", {"STI 014", "STI 001", "STI 002", "STI 003", "STI 101"}, 0),
                                                            number("baseline", "Baseline from", "", -100.0, -300.0, 0.0, 10.0, 0, "ms"),
                                                            number("rejection", "Rejection (grad)", "", 4000.0, 1000.0, 8000.0, 100.0, 0, "fT/cm"),
                                                            toggle("reject", "Reject EOG artifacts", "", true)};
        add_controls(averaging, parameters);
        FormView& averagingView = form_view(averaging, true);
        std::vector<InspectorSection> sections;
        InspectorSection session;
        session.id = "session";
        session.title = "Recording";
        session.rows = {InspectorRow{"File", "sub-07_run-02_meg.fif", StatusSeverity::Neutral, false, -1.0},
                        InspectorRow{"Duration", "00:12:34", StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Size", "1.84 GB", StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Free disk", "412 GB", StatusSeverity::Neutral, true, 0.62}};
        sections.push_back(session);
        InspectorSection averagingSection;
        averagingSection.id = "averaging";
        averagingSection.title = "Averaging";
        averagingSection.chip = "Running";
        averagingSection.chip_severity = StatusSeverity::Positive;
        averagingSection.client = &averagingView;
        averagingSection.client_height = 236.0;
        sections.push_back(averagingSection);
        InspectorSection quality;
        quality.id = "quality";
        quality.title = "Signal quality";
        quality.chip = "2 bad";
        quality.chip_severity = StatusSeverity::Warning;
        quality.rows = {InspectorRow{"Bad channels", "MEG 2443, EEG 053", StatusSeverity::Warning, false, -1.0},
                        InspectorRow{"HPI goodness", "0.991", StatusSeverity::Positive, true, 0.91},
                        InspectorRow{"Line noise", "\xE2\x88\x92"
                                                   "38 dB",
                                     StatusSeverity::Neutral, true, -1.0}};
        sections.push_back(quality);
        m_shell.set_inspector("Session", std::move(sections));

        EventStripContent strip;
        strip.start = 694.0;
        strip.end = 754.0;
        strip.now = 754.0;
        strip.keys = {MarkerKey{"1", "Standard", m_theme.accent_foreground}, MarkerKey{"2", "Deviant", m_theme.trace_color(Theme::TraceType::EOG)},
                      MarkerKey{"M", "Note", m_theme.lime}};
        for (int stepIndex = 0; 694.6 + 1.1 * static_cast<double>(stepIndex) < 754.0; ++stepIndex) {
            const double time = 694.6 + 1.1 * static_cast<double>(stepIndex);
            const bool deviant2 = static_cast<int>(time * 3.0) % 5 == 0;
            strip.markers.push_back(TimelineMarker{time, deviant2 ? "2" : "1", deviant2 ? m_theme.trace_color(Theme::TraceType::EOG) : m_theme.accent_foreground, false, 0.0});
        }
        strip.markers.push_back(TimelineMarker{731.2, "Subject coughed", m_theme.lime, true, 0.0});
        strip.summary = "684 events \xC2\xB7 128 deviants";
        m_shell.set_event_strip(strip);
        common_status("Acquisition service \xC2\xB7 pid 41213", "oddball-study.mna");
        m_shell.set_alerts({AlertEntry{"coil4", StatusSeverity::AlarmMedium, "HPI coil 4 fits poorly", "Goodness 0.962. Check that the coil is attached.", "12:31:07", false},
                            AlertEntry{"line", StatusSeverity::AlarmLow, "Line noise on EEG 012", "50 Hz at \xE2\x88\x92"
                                                                                                  "31 dB; the notch filter is on.",
                                       "12:18:44", false}});
        ToastMessage toast;
        toast.id = "average";
        toast.title = "Deviant average reached 60 trials";
        toast.message = "The N100m is stable; the mismatch response is forming.";
        toast.severity = StatusSeverity::Info;
        toast.action_label = "Show";
        m_shell.show_toast(toast);
    }

    void build_mri()
    {
        m_recording = true;
        m_shell.set_identity("MNE Scan", "sub-12  \xC2\xB7  F, 29 y", "Closed-loop rt-fMRI  \xC2\xB7  block 3");
        m_shell.set_steps(steps(3));
        m_shell.set_recording(RecordingState::Recording, 428000, "rtfmri-block3.mnx");
        m_shell.set_health({HealthIndicator{"scanner", "Scanner", "blochsim", StatusSeverity::Positive, ""},
                            HealthIndicator{"loop", "Loop", "38 ms", StatusSeverity::Positive, ""},
                            HealthIndicator{"motion", "Motion", "0.3 mm", StatusSeverity::Positive, ""}});
        const int n = m_data.sliceSize;
        // k-space of the slice at a quarter of the resolution
        std::vector<float> small(static_cast<std::size_t>((n / 2) * (n / 2)));
        for (int y = 0; y < n / 2; ++y) {
            for (int x = 0; x < n / 2; ++x) {
                small[cell(x, y, n / 2)] = m_data.slice[cell(2 * x, 2 * y, n)];
            }
        }
        m_kspace = kspace_image(small, n / 2, 86);
        m_frame = grey_image(m_data.slice, n);
        PaintedView& kspace = painted([this](Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics) {
            paint_image_well(canvas, area, t, metrics, m_kspace, {"k-space", "line 86 / 128", "EPI \xC2\xB7 single shot", "TE 30 ms"}, false, 86);
        });
        WorkbenchTile kspaceTile = tile("kspace", "k-space", "128 \xC3\x97 128 \xC2\xB7 EPI", Icon::Cube, kspace);
        kspaceTile.status = StatusSeverity::Info;
        kspaceTile.status_text = "Acquiring";
        QuickControl scaleControl = quick("scale", QuickControl::Kind::Choice, "Scale");
        scaleControl.options = {"Log", "Linear"};
        kspaceTile.quick_controls = {scaleControl};
        m_workspace.add_tile(kspaceTile);
        PaintedView& frame = painted([this](Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics) {
            paint_image_well(canvas, area, t, metrics, m_frame, {m_data.realMri ? "sample \xC2\xB7 T1" : "phantom", "frame 214", "axial \xC2\xB7 2.0 mm", "\xCE\x94 0.3 mm"}, true, -1);
        });
        WorkbenchTile frameTile = tile("frame", "Reconstructed frame", "Frame 214 \xC2\xB7 TR 2.0 s", Icon::Image, frame);
        frameTile.view_kinds = {"Axial", "Sagittal", "Coronal"};
        m_workspace.add_tile(frameTile, "kspace", DockSide::Right);
        PaintedView& eeg = painted([this](Canvas& canvas, const Rect& area, const Theme& t, const TextMetrics& metrics) {
            paint_traces(canvas, area, t, metrics, m_data.eeg, 0.74, true, {});
        });
        WorkbenchTile eegTile = tile("eeg", "EEG in the scanner", "32 ch \xC2\xB7 5 kHz \xC2\xB7 AAS corrected", Icon::Wave, eeg);
        eegTile.status = StatusSeverity::Positive;
        eegTile.status_text = "Live";
        QuickControl correction = quick("aas", QuickControl::Kind::Toggle, "Gradient correction", Icon::Filter);
        correction.on = true;
        eegTile.quick_controls = {correction};
        m_workspace.add_tile(eegTile, {}, DockSide::Bottom);
        WorkbenchTile loop = tile("loop", "Closed loop", "Sequence feedback", Icon::Zap, painted(paint_closed_loop));
        loop.status = StatusSeverity::Positive;
        loop.status_text = "Locked";
        m_workspace.add_tile(loop, "eeg", DockSide::Right);

        SettingsForm& sequence = new_form();
        const std::vector<ControlDescription> parameters = {number("tr", "Repetition time", "", 2000.0, 500.0, 4000.0, 50.0, 0, "ms"),
                                                            number("te", "Echo time", "", 30.0, 10.0, 80.0, 1.0, 0, "ms"),
                                                            number("flip", "Flip angle", "", 77.0, 5.0, 90.0, 1.0, 0, "\xC2\xB0"),
                                                            choice("readout", "Readout", "", {"EPI", "Spiral", "Radial"}, 0),
                                                            toggle("motion", "Prospective motion correction", "", true)};
        add_controls(sequence, parameters);
        FormView& sequenceView = form_view(sequence, true);
        std::vector<InspectorSection> sections;
        InspectorSection node;
        node.id = "sequence";
        node.title = "Sequence engine";
        node.chip = "Running";
        node.chip_severity = StatusSeverity::Positive;
        node.client = &sequenceView;
        node.client_height = 232.0;
        sections.push_back(node);
        InspectorSection latency;
        latency.id = "latency";
        latency.title = "Latency";
        latency.rows = {InspectorRow{"Reconstruction", "17 ms", StatusSeverity::Positive, true, 0.17}, InspectorRow{"EEG trigger", "8 ms", StatusSeverity::Positive, true, 0.08},
                        InspectorRow{"Loop", "38 ms", StatusSeverity::Positive, true, 0.38}};
        sections.push_back(latency);
        InspectorSection safety;
        safety.id = "safety";
        safety.title = "Safety";
        safety.rows = {InspectorRow{"SAR (head)", "1.4 W/kg", StatusSeverity::Positive, true, 0.44}, InspectorRow{"PNS", "62 %", StatusSeverity::Neutral, true, 0.62}};
        sections.push_back(safety);
        m_shell.set_inspector("Sequence", std::move(sections));
        EventStripContent strip;
        strip.start = 368.0;
        strip.end = 428.0;
        strip.now = 428.0;
        strip.keys = {MarkerKey{"V", "Volume", m_theme.accent_foreground}, MarkerKey{"1", "Feedback", m_theme.lime}};
        for (int stepIndex = 0; 368.4 + 2.0 * static_cast<double>(stepIndex) < 428.0; ++stepIndex) {
            const double time = 368.4 + 2.0 * static_cast<double>(stepIndex);
            strip.markers.push_back(TimelineMarker{time, "V", m_theme.accent_foreground, false, 0.0});
        }
        for (int stepIndex = 0; 371.0 + 9.7 * static_cast<double>(stepIndex) < 428.0; ++stepIndex) {
            const double time = 371.0 + 9.7 * static_cast<double>(stepIndex);
            strip.markers.push_back(TimelineMarker{time, "1", m_theme.lime, true, 0.0});
        }
        strip.summary = "214 volumes \xC2\xB7 22 feedback";
        m_shell.set_event_strip(strip);
        common_status("Acquisition service \xC2\xB7 blochsim://3T", "closed-loop-rtfmri.mna");
    }

    void build_fnirs()
    {
        m_recording = true;
        m_shell.set_identity("MNE Scan", "sub-03  \xC2\xB7  F, 41 y", "Finger tapping  \xC2\xB7  run 1");
        m_shell.set_steps(steps(3));
        m_shell.set_recording(RecordingState::Recording, 186000, "tapping-run1.snirf");
        m_shell.set_health({HealthIndicator{"sci", "SCI", "44/48 good", StatusSeverity::Positive, ""},
                            HealthIndicator{"motion", "Motion", "low", StatusSeverity::Positive, ""},
                            HealthIndicator{"rate", "Data", "10 Hz", StatusSeverity::Positive, ""}});
        WorkbenchTile optodes = tile("optodes", "Optodes", "16 sources \xC2\xB7 16 detectors \xC2\xB7 48 ch", Icon::Target, painted(paint_optodes));
        optodes.status = StatusSeverity::Warning;
        optodes.status_text = "4 poor";
        optodes.view_kinds = {"Quality", "HbO map"};
        m_workspace.add_tile(optodes);
        WorkbenchTile traces = tile("hb", "Haemoglobin", "HbO \xC2\xB7 HbR \xC2\xB7 10 Hz", Icon::Droplet, painted(paint_haemoglobin));
        traces.status = StatusSeverity::Positive;
        traces.status_text = "Live";
        QuickControl kind = quick("kind", QuickControl::Kind::Choice, "Signal");
        kind.options = {"Hb", "OD", "Raw"};
        QuickControl motionControl = quick("tddr", QuickControl::Kind::Toggle, "Motion correction", Icon::Filter);
        motionControl.on = true;
        traces.quick_controls = {kind, motionControl};
        m_workspace.add_tile(traces, "optodes", DockSide::Right);
        WorkbenchTile average = tile("block", "Block average", "Tapping \xC2\xB7 6 blocks", Icon::Activity, painted(paint_block_average));
        m_workspace.add_tile(average, "optodes", DockSide::Bottom);
        std::vector<InspectorSection> sections;
        InspectorSection quality;
        quality.id = "quality";
        quality.title = "Signal quality";
        quality.chip = "4 poor";
        quality.chip_severity = StatusSeverity::Warning;
        quality.rows = {InspectorRow{"Left motor", "0.93", StatusSeverity::Positive, true, 0.93}, InspectorRow{"Right motor", "0.91", StatusSeverity::Positive, true, 0.91},
                        InspectorRow{"S6\xE2\x80\x93"
                                     "D5",
                                     "0.42", StatusSeverity::AlarmMedium, true, 0.42},
                        InspectorRow{"Heart rate", "68 bpm", StatusSeverity::Neutral, true, -1.0}};
        sections.push_back(quality);
        InspectorSection processing;
        processing.id = "processing";
        processing.title = "Processing";
        processing.rows = {InspectorRow{"Beer\xE2\x80\x93Lambert", "PPF 6.0", StatusSeverity::Neutral, true, -1.0},
                           InspectorRow{"Band-pass", "0.01\xE2\x80\x93"
                                                     "0.5 Hz",
                                        StatusSeverity::Neutral, true, -1.0},
                           InspectorRow{"Short channels", "8 regressed", StatusSeverity::Neutral, true, -1.0}};
        sections.push_back(processing);
        m_shell.set_inspector("fNIRS", std::move(sections));
        EventStripContent strip;
        strip.start = 126.0;
        strip.end = 186.0;
        strip.now = 186.0;
        strip.keys = {MarkerKey{"1", "Tapping", m_theme.accent_foreground}, MarkerKey{"2", "Rest", m_theme.subtle_text}};
        for (int stepIndex = 0; 130.0 + 15.0 * static_cast<double>(stepIndex) < 186.0; ++stepIndex) {
            const double time = 130.0 + 15.0 * static_cast<double>(stepIndex);
            const bool task = static_cast<int>((time - 130.0) / 15.0) % 2 == 0;
            strip.markers.push_back(TimelineMarker{time, task ? "1" : "2", task ? m_theme.accent_foreground : m_theme.subtle_text, false, 0.0});
        }
        strip.summary = "12 blocks";
        m_shell.set_event_strip(strip);
        common_status("Acquisition service \xC2\xB7 NIRx NIRSport 2", "finger-tapping.mna");
    }

    const Theme& m_theme;
    const ScreenData& m_data;
    bool m_live = false;
    std::unique_ptr<TraceBuffer> m_liveBuffer;
    std::unique_ptr<TraceViewClient> m_liveTraces;
    int m_streamed = 0;
    std::vector<std::unique_ptr<PaintedView>> m_views;
    std::vector<std::unique_ptr<SettingsForm>> m_forms;
    std::vector<std::unique_ptr<FormView>> m_formViews;
    std::shared_ptr<Image> m_kspace;
    std::shared_ptr<Image> m_frame;
    TileWorkspace m_workspace;
    WorkbenchShell m_shell;
    bool m_recording = false;
    std::int64_t m_start = -1;
    std::int64_t m_lastSecond = -1;
};

} // namespace

//=============================================================================================================

std::string screen_name(Screen screen)
{
    switch (screen) {
        case Screen::Welcome:
            return "welcome";
        case Screen::Devices:
            return "devices";
        case Screen::Record:
            return "record";
        case Screen::Palette:
            return "palette";
        case Screen::MRI:
            return "mri";
        case Screen::FNIRS:
            return "fnirs";
    }
    return "screen";
}

//=============================================================================================================

std::unique_ptr<ScanScreen> make_screen(Screen screen, const Theme& theme, const std::filesystem::path& data_dir, bool live)
{
    return std::make_unique<Screens>(screen, theme, screen_data(data_dir), live);
}

} // namespace workbench_example
