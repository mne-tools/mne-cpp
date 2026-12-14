//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     backend_bench.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt vs SDL3 benchmark (D65): the scenes of MNE Analyze, the raw trace view and the plot widgets
 *           through the GPUFrame renderers of both backends.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "backend_bench.h"

#include "conformance_renderers.h"
#include <analyze_brain_scene.h>
#include <analyze_commands.h>
#include <analyze_session.h>
#include <analyze_window.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/mri_slice_object.h>
#include <mne/viz/figures/chart_figure.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/image_plot.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/viz/host/trace_view_client.h>
#include <mne/viz/panels/figure_view.h>
#include <mne/viz/views/trace_buffer.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/workbench_shell.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#endif

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================

namespace
{

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

/** The command line of --bench. */
struct BenchOptions
{
    std::filesystem::path out;
    std::filesystem::path png_dir;
    std::filesystem::path data;
    std::vector<std::string> scenes;
    int frames = 300;
    int warmup = 30;
    int width = 1280;
    int height = 800;
    double ratio = 2.0;
};

/** A scene: what it draws, and how its frame @p i changes it, so that every frame has work to do. */
struct BenchScene
{
    std::string name;
    std::string kind; // "2d" or "3d"
    std::string description;
    RenderSurfaceClient* client = nullptr;
    std::function<void()> rewind;           // back to the state of frame 0, before each renderer
    std::function<void(int frame)> advance; // the input of frame i
};

/** Frame times and CPU time of one scene drawn by one renderer. */
struct BenchResult
{
    std::string scene;
    std::string kind;
    std::string renderer;
    std::string backend;
    std::string description;
    std::vector<double> frame_ms;
    double cpu_ms_per_frame = 0.0;
    std::string png;
};

/** @return The CPU time the process used so far, user and system, in milliseconds. */
double process_cpu_ms()
{
#if defined(_WIN32)
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        return 0.0;
    }
    const auto ticks = [](const FILETIME& t) {
        return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime);
    };
    return (ticks(kernel) + ticks(user)) / 1.0e4; // 100 ns ticks
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    const auto ms = [](const timeval& t) {
        return static_cast<double>(t.tv_sec) * 1.0e3 + static_cast<double>(t.tv_usec) / 1.0e3;
    };
    return ms(usage.ru_utime) + ms(usage.ru_stime);
#endif
}

/** @return The value below which @p share of the sorted @p values lie (nearest rank). */
double percentile(std::vector<double> values, double share)
{
    if (values.empty()) {
        return 0.0;
    }
    std::ranges::sort(values);
    const auto rank = static_cast<std::size_t>(std::ceil(share * static_cast<double>(values.size())));
    return values[std::clamp<std::size_t>(rank, 1, values.size()) - 1];
}

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** Updates the frame until @p done or the time is up. */
bool pump(ApplicationFrame& frame, const std::function<bool()>& done, std::chrono::milliseconds limit = 120s)
{
    const auto until = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < until) {
        frame.update(now_ms());
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

/** Writes an image as PNG (without its alpha channel, as a window shows it on black). */
bool write_png(const Image& image, const std::filesystem::path& path)
{
    RasterImage rgb(image.width, image.height);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.set_pixel(x, y, {c.r, c.g, c.b});
        }
    }
    std::filesystem::create_directories(path.parent_path());
    return rgb.save_png(path).has_value();
}

/** Sizes a client like a window of the benchmark. */
void size_client(RenderSurfaceClient& client, const BenchOptions& options, const TextMetrics& metrics)
{
    RenderSurfaceSize size;
    size.width = options.width;
    size.height = options.height;
    size.pixel_width = static_cast<int>(std::lround(options.width * options.ratio));
    size.pixel_height = static_cast<int>(std::lround(options.height * options.ratio));
    size.device_pixel_ratio = options.ratio;
    client.set_text_metrics(&metrics);
    client.resize(size);
}

/** Draws a scene with a renderer: warm-up, the timed frames and the last frame read back as PNG. */
BenchResult measure(const BenchScene& scene, ConformanceRenderer& renderer, const BenchOptions& options, const TextMetrics& metrics)
{
    BenchResult result;
    result.scene = scene.name;
    result.kind = scene.kind;
    result.renderer = renderer.name;
    result.backend = renderer.backend;
    result.description = scene.description;
    // Each scene starts with fresh GPU objects: renderers keep them by the handles of one producer
    renderer.reset();
    renderer.set_fonts(FontLibrary::shared());
    size_client(*scene.client, options, metrics);
    scene.rewind();
    const int pixelWidth = static_cast<int>(std::lround(options.width * options.ratio));
    const int pixelHeight = static_cast<int>(std::lround(options.height * options.ratio));
    const GPUFrameTarget target = renderer.target(pixelWidth, pixelHeight, options.ratio);
    const int total = options.warmup + options.frames;
    double cpuStart = 0.0;
    for (int i = 0; i < total; ++i) {
        if (i == options.warmup) {
            cpuStart = process_cpu_ms();
        }
        const auto start = std::chrono::steady_clock::now();
        scene.advance(i);
        // The frame first: a client may only know its resources once it built a frame
        const GPUFrame frame = scene.client->frame(target);
        if (!renderer.draw(frame, scene.client->resources())) {
            std::fprintf(stderr, "%s: %s could not draw frame %d\n", scene.name.c_str(), renderer.name.c_str(), i);
            result.frame_ms.clear();
            return result;
        }
        if (i >= options.warmup) {
            result.frame_ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
    }
    result.cpu_ms_per_frame = options.frames > 0 ? (process_cpu_ms() - cpuStart) / options.frames : 0.0;
    if (!options.png_dir.empty()) {
        // The last frame once more, read back: the same content as the timed frames
        const GPUFrame frame = scene.client->frame(target);
        const Image image = renderer.render(frame, scene.client->resources());
        const std::filesystem::path png = options.png_dir / std::format("{}_{}.png", scene.name, renderer.backend);
        if (image.width > 0 && write_png(image, png)) {
            result.png = utf8_from_path(png);
        }
    }
    return result;
}

/** @return The line plot, the image and the time-frequency map of ex_plot_widgets, changing with each frame. */
struct PlotWidgets
{
    LineChart line;
    ImagePlot image;
    ImagePlot tf;
    ChartFigure lineFigure{ChartFigure::painter_of(line)};
    ChartFigure imageFigure{ChartFigure::painter_of(image)};
    ChartFigure tfFigure{ChartFigure::painter_of(tf)};
    FigureView lineView{lineFigure};
    FigureView imageView{imageFigure};
    FigureView tfView{tfFigure};
    TileWorkspace workspace;

    PlotWidgets()
    {
        line.set_title("sin(2 pi 10 t)");
        line.set_x_label("t [s]");
        line.set_y_label("amplitude");
        image.set_colormap("viridis");
        image.set_title("Trials");
        image.set_x_label("Time [s]");
        image.set_y_label("Trial");
        image.set_colorbar_label("Value");
        tf.set_colormap("jet");
        set_frame(0);
        std::string previous;
        int index = 0;
        for (auto [title, client] : std::initializer_list<std::pair<const char*, RenderSurfaceClient*>>{{"Line chart", &lineView}, {"Image", &imageView}, {"Time-frequency", &tfView}}) {
            WorkbenchTile tile;
            tile.id = std::format("tile{}", index++);
            tile.title = title;
            tile.client = client;
            tile.closable = false;
            workspace.add_tile(tile, previous, previous.empty() ? DockSide::Center : DockSide::Right);
            previous = tile.id;
        }
    }

    /** The data of frame @p i: the sine, the trial image and the spectrum shift with i. */
    void set_frame(int i)
    {
        const double phase = 0.05 * i;
        std::vector<double> x(2000);
        std::vector<double> y(2000);
        for (std::size_t k = 0; k < x.size(); ++k) {
            x[k] = static_cast<double>(k) / 1000.0;
            y[k] = std::sin(2.0 * std::numbers::pi * 10.0 * x[k] + phase);
        }
        line.set_data(x, y);
        Eigen::MatrixXd trials(60, 400);
        for (Eigen::Index r = 0; r < trials.rows(); ++r) {
            for (Eigen::Index c = 0; c < trials.cols(); ++c) {
                trials(r, c) = std::sin(0.05 * static_cast<double>(c) + 0.1 * static_cast<double>(r) + phase);
            }
        }
        image.set_data(trials);
        image.set_extent(0.0, 0.4, 60.0, 1.0);
        Eigen::MatrixXd power = Eigen::MatrixXd::Zero(50, 200);
        const int band = 10 + (i % 30);
        power.middleRows(band, 5).setConstant(1.0);
        tf.set_time_frequency(power, 100.0, 0.0, 50.0);
        lineFigure.refresh();
        imageFigure.refresh();
        tfFigure.refresh();
    }
};

/** The first 60 MEG and EEG channels of the sample recording, 20 s, in the trace view of MNE Browse. */
struct TraceScene
{
    TraceBuffer buffer;
    TraceViewClient client;
    double sfreq = 0.0;
    bool loaded = false;

    explicit TraceScene(const std::filesystem::path& file)
    {
        Expected<Raw> raw = read_raw_fif(file);
        if (!raw) {
            std::fprintf(stderr, "trace_view: %s\n", raw.error().what());
            return;
        }
        const Eigen::RowVectorXi picks = raw->info.pick_types(true, true, false, {}, raw->info.bads);
        const Eigen::Index channels = std::min<Eigen::Index>(60, picks.size());
        sfreq = raw->info.sfreq;
        Eigen::MatrixXd data;
        Eigen::MatrixXd times;
        if (!raw->read_raw_segment(data, times, raw->first_samp, raw->first_samp + static_cast<int>(20.0 * sfreq) - 1, picks.head(channels))) {
            std::fprintf(stderr, "trace_view: cannot read %s\n", utf8_from_path(file).c_str());
            return;
        }
        std::vector<TraceBuffer::ChannelSpec> specs;
        for (Eigen::Index c = 0; c < channels; ++c) {
            const ChannelInfo& info = raw->info.chs[static_cast<std::size_t>(picks(c))];
            TraceBuffer::ChannelSpec spec;
            spec.name = info.ch_name;
            spec.type_label = info.kind == FIFFV_EEG_CH ? "EEG" : "MEG";
            spec.default_scale = info.kind == FIFFV_EEG_CH ? 40e-6f : (info.unit == FIFF_UNIT_T_M ? 4e-11f : 2e-12f);
            specs.push_back(std::move(spec));
        }
        buffer.set_channels(std::move(specs));
        buffer.set_sample_rate(static_cast<float>(sfreq));
        buffer.set_capacity(static_cast<int>(data.cols()));
        buffer.set_data(data, 0);
        TraceView& view = client.view();
        view.set_sfreq(sfreq);
        view.set_first_file_sample(0);
        view.set_visible_channel_count(static_cast<int>(channels));
        view.set_samples_per_pixel(4.0);
        client.set_source(&buffer);
        loaded = true;
    }

    /** Frame @p i scrolls 25 samples further, wrapping before the end of the 20 s. */
    void set_frame(int i)
    {
        client.view().set_scroll_sample(std::fmod(25.0 * i, 10.0 * sfreq));
    }
};

/** A 3-D scene turned 2 degrees per frame from the same camera for every renderer. */
void add_turning_scene(std::vector<BenchScene>& scenes, std::string name, std::string description, BrainSceneView& view, std::function<void(int)> extra = {})
{
    const Eigen::Quaternionf start = view.cameraRotation();
    BenchScene scene;
    scene.name = std::move(name);
    scene.kind = "3d";
    scene.description = std::move(description);
    scene.client = &view;
    scene.rewind = [&view, start]() {
        view.setAutomatedRotation(false);
        view.setInitialCameraRotation(start);
        view.setAutomatedRotation(true);
    };
    scene.advance = [&view, also = std::move(extra)](int i) {
        view.tick(33 * static_cast<std::int64_t>(i));
        if (also) {
            also(i);
        }
    };
    scenes.push_back(std::move(scene));
}

/** A 2-D client the pointer moves over, so that what it highlights under the pointer changes with each frame. */
BenchScene hovered_scene(std::string name, std::string description, RenderSurfaceClient& client, const BenchOptions& options)
{
    BenchScene scene;
    scene.name = std::move(name);
    scene.kind = "2d";
    scene.description = std::move(description);
    scene.client = &client;
    scene.rewind = [] {
    };
    scene.advance = [&client, width = options.width, height = options.height](int i) {
        client.tick(16 * static_cast<std::int64_t>(i));
        PointerEvent move;
        move.type = PointerEvent::Type::Move;
        move.x = std::fmod(37.0 * i, static_cast<double>(width));
        move.y = std::fmod(23.0 * i, static_cast<double>(height));
        move.timestamp_ms = 16 * static_cast<std::int64_t>(i);
        client.handle_pointer(move);
    };
    return scene;
}

std::string json_string(std::string_view text)
{
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

bool parse(int argc, char* argv[], BenchOptions& options)
{
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (!hasValue) {
            std::fprintf(stderr, "%s needs a value\n", argv[i]);
            return false;
        }
        const std::string_view value = argv[++i];
        if (arg == "--out") {
            options.out = path_from_utf8(value);
        } else if (arg == "--png-dir") {
            options.png_dir = path_from_utf8(value);
        } else if (arg == "--data") {
            options.data = path_from_utf8(value);
        } else if (arg == "--frames") {
            options.frames = to_int(value).value_or(-1);
        } else if (arg == "--warmup") {
            options.warmup = to_int(value).value_or(-1);
        } else if (arg == "--width") {
            options.width = to_int(value).value_or(-1);
        } else if (arg == "--height") {
            options.height = to_int(value).value_or(-1);
        } else if (arg == "--ratio") {
            options.ratio = to_double(value).value_or(-1.0);
        } else if (arg == "--scenes") {
            std::stringstream list{std::string(value)};
            for (std::string scene; std::getline(list, scene, ',');) {
                options.scenes.push_back(scene);
            }
        } else {
            std::fprintf(stderr, "unknown option %s\n", argv[i - 1]);
            return false;
        }
    }
    if (options.frames < 1 || options.warmup < 0 || options.width < 1 || options.height < 1 || options.ratio <= 0.0) {
        std::fprintf(stderr, "--frames, --width, --height and --ratio must be positive, --warmup not negative\n");
        return false;
    }
    return true;
}

} // namespace

//=============================================================================================================

int run_backend_bench(int argc, char* argv[])
{
    BenchOptions options;
    options.data = resource_path("data/MNE-sample-data");
    if (!parse(argc, argv, options)) {
        return 1;
    }
    std::vector<std::string> skipped;
    std::vector<ConformanceRenderer> renderers = sdl_renderers(skipped);
    for (ConformanceRenderer& renderer : qt_renderers(skipped)) {
        renderers.push_back(std::move(renderer));
    }
    for (const std::string& reason : skipped) {
        std::printf("SKIP %s\n", reason.c_str());
    }
    if (renderers.empty()) {
        std::printf("SKIP the benchmark: no GPU renderer here\n");
        return 0;
    }
    const std::filesystem::path raw = options.data / "MEG" / "sample" / "sample_audvis_raw.fif";
    if (!std::filesystem::exists(raw)) {
        std::fprintf(stderr, "the benchmark needs the MNE sample data in %s (--data)\n", utf8_from_path(options.data).c_str());
        return 1;
    }
    const FontTextMetrics metrics(FontLibrary::shared());
    std::vector<BenchScene> scenes;

    // 2-D: the plot widgets and the trace view
    PlotWidgets plots;
    scenes.push_back(BenchScene{"plot_widgets", "2d", "the line chart, image and time-frequency map of ex_plot_widgets as tiles, their data changing", &plots.workspace,
                                [&plots] { plots.set_frame(0); }, [&plots](int i) { plots.set_frame(i); }});
    TraceScene traces(raw);
    if (!traces.loaded) {
        return 1;
    }
    scenes.push_back(BenchScene{"trace_view", "2d", "60 MEG and EEG channels of sample_audvis_raw.fif in the trace view, scrolling", &traces.client,
                                [&traces] { traces.set_frame(0); }, [&traces](int i) { traces.set_frame(i); }});

    // MNE Analyze, headless: the panels of its frame, then the sample data's dSPM in its views
    const TemporaryDirectory settings("test_viz_backend_bench");
    Application application(analyze_application_description(), settings.path() / "settings");
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session, options.data);
    std::unique_ptr<AnalyzeWindow> owner;
    ApplicationFrame frame(application, ApplicationFrame::Options{});
    owner = std::make_unique<AnalyzeWindow>(frame, application, session);
    AnalyzeWindow& window = *owner;
    frame.start();
    frame.update(now_ms());
    window.chrome_command("rail.cookbook");
    frame.update(now_ms());
    scenes.push_back(hovered_scene("application_frame", "the frame of MNE Analyze - menu, rail, cookbook panel and welcome screen - with the pointer moving over it",
                                   frame.root(), options));

    std::vector<BenchResult> results;
    const auto wanted = [&options](const std::string& name) {
        return options.scenes.empty() || std::ranges::find(options.scenes, name) != options.scenes.end();
    };
    const auto run = [&](const BenchScene& scene) {
        if (!wanted(scene.name)) {
            return true;
        }
        for (ConformanceRenderer& renderer : renderers) {
            BenchResult result = measure(scene, renderer, options, metrics);
            if (result.frame_ms.empty()) {
                return false;
            }
            std::printf("%-18s %-22s median %7.3f ms  p95 %7.3f ms  CPU %7.3f ms/frame\n", scene.name.c_str(), renderer.name.c_str(), percentile(result.frame_ms, 0.5),
                        percentile(result.frame_ms, 0.95), result.cpu_ms_per_frame);
            results.push_back(std::move(result));
        }
        return true;
    };
    bool ok = true;
    for (const BenchScene& scene : scenes) {
        ok = run(scene) && ok;
    }
    scenes.clear();

    // The sample data through the welcome card: the dSPM of the left auditory response, the MRI and the responses
    BrainSceneView slicesView;
    std::vector<MRISliceObject> slices;
    if (window.chrome_command("welcome.preset.sample") && pump(frame, [&] { return session.estimate() != nullptr; }) &&
        pump(frame, [&] { return window.brain().estimate_shown(); })) {
        window.brain().settle();
        window.multimodal().settle();
        frame.update(now_ms());
        BrainSceneView& brain = window.brain().view();
        // Played back and forth through the 21 samples around the peak MNE Analyze shows, so the estimate stays on the cortex
        const int last = std::max(0, brain.stcNumTimePoints() - 1);
        const int peak = std::clamp(brain.closestStcIndex(static_cast<float>(session.view().time)), 0, last);
        add_turning_scene(scenes, "brain_estimate", "the dSPM of the left auditory response on the cortex of MNE Analyze's brain view, turning and playing around its peak",
                          brain, [&brain, peak, last](int i) { brain.setTimePoint(std::clamp(peak - 10 + std::abs(i % 40 - 20), 0, last)); });

        // The MRI of the session in a scene of its own: the three slices through the crosshair, turning
        if (const std::shared_ptr<const MRIVolume> volume = session.mri()) {
            const std::array<double, 3>& at = session.view().crosshair;
            slices = MRISliceObject::orthogonal(*volume, Eigen::Vector3f(static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2])));
            for (std::size_t i = 0; i < slices.size(); ++i) {
                slicesView.setSlice(static_cast<int>(i), &slices[i]);
            }
            slicesView.setInfoPanelVisible(false);
            slicesView.setCameraFocusOverride(Eigen::Vector3f(static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2])), 0.26f);
            add_turning_scene(scenes, "mri_slices", "the axial, coronal and sagittal slices of the sample T1 through the crosshair, turning", slicesView);
        } else {
            std::fprintf(stderr, "mri_slices: the session has no MRI\n");
            ok = false;
        }
        add_turning_scene(scenes, "multimodal", "the multimodal scene of MNE Analyze: MRI slices, cortex, sensors and digitizer points, turning", window.multimodal().view());
        if (const WorkbenchTile* evoked = frame.workspace().tile("evoked"); evoked != nullptr && evoked->client != nullptr) {
            scenes.push_back(hovered_scene("evoked_channels", "the evoked responses of the sample data in MNE Analyze's channel view (butterfly), with the pointer moving over it",
                                           *evoked->client, options));
        }
        for (const BenchScene& scene : scenes) {
            ok = run(scene) && ok;
        }
    } else {
        std::fprintf(stderr, "MNE Analyze did not show the sample data's estimate\n");
        ok = false;
    }

    if (!options.out.empty()) {
        std::ofstream out(options.out);
        out << "{\n  \"frames\": " << options.frames << ", \"warmup\": " << options.warmup << ", \"width\": " << options.width << ", \"height\": " << options.height
            << ", \"ratio\": " << options.ratio << ",\n  \"results\": [\n";
        for (std::size_t r = 0; r < results.size(); ++r) {
            const BenchResult& result = results[r];
            const auto [low, high] = std::ranges::minmax(result.frame_ms);
            out << std::format("    {{\"scene\": {}, \"kind\": {}, \"renderer\": {}, \"backend\": {}, \"description\": {}, \"frames\": {}, \"median_ms\": {:.4f}, \"p95_ms\": {:.4f}, "
                               "\"min_ms\": {:.4f}, \"max_ms\": {:.4f}, \"cpu_ms_per_frame\": {:.4f}, \"gpu_ms\": null, \"png\": {}}}{}\n",
                               json_string(result.scene), json_string(result.kind), json_string(result.renderer), json_string(result.backend), json_string(result.description),
                               result.frame_ms.size(),
                               percentile(result.frame_ms, 0.5), percentile(result.frame_ms, 0.95), low, high, result.cpu_ms_per_frame,
                               result.png.empty() ? std::string("null") : json_string(result.png), r + 1 < results.size() ? "," : "");
        }
        out << "  ]\n}\n";
        std::printf("wrote %s\n", utf8_from_path(options.out).c_str());
    }
    return ok ? 0 : 1;
}
