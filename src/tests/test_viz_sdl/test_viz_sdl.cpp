//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_sdl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the SDL3 backend of mne_viz: SDLHost on SDL's dummy video driver (software fallback, input, text
 *           editing, cursors, clipboard, windows), and
 *           SDLOffscreenRenderer against the software renderer on every GPU driver usable without a window (Metal,
 *           Direct3D 12, Vulkan).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/host/sdl_host.h>
#include <mne/viz/backends/sdl/renderer/sdl_offscreen_renderer.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/gpu/brain_frame.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/views/camera.h>
#include <mne/viz/workbench/surface_compositor.h>
#include <mne/viz/workbench/workbench_host.h>

#include <SDL3/SDL.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <optional>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

/** A client of two layers - chrome with text, and a card that moves - that records what reaches it. */
class CardClient : public RenderSurfaceClient
{
public:
    GPUFrame frame(const GPUFrameTarget& target) override
    {
        ++frames;
        const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
        const double width = target.pixel_width / ratio;
        m_compositor.begin(target, Color{246, 247, 249});
        m_compositor.add_layer("chrome", Rect{0.0, 0.0, width, 48.0}, 1, [width]() {
            Canvas canvas(width, 48.0, Color{255, 255, 255});
            canvas.set_antialiasing(true);
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(Color{1, 76, 163}));
            canvas.draw_rounded_rect(Rect{12.0, 10.0, 28.0, 28.0}, 6.0, 6.0);
            canvas.set_pen(Color{20, 30, 40});
            canvas.draw_text(Rect{52.0, 0.0, 200.0, 48.0}, Align::Left, "MNE Scan");
            return canvas.take();
        });
        m_compositor.add_fill(Rect{0.0, 48.0, width, 1.0}, Color{0, 0, 0, 40});
        m_compositor.add_layer("card", Rect{card_x, 80.0, 160.0, 90.0}, 1, []() {
            Canvas canvas(160.0, 90.0);
            canvas.set_antialiasing(true);
            canvas.set_pen(Pen{Color{1, 76, 163}, 2.0});
            canvas.set_brush(Brush::solid(Color{230, 240, 255, 230}));
            canvas.draw_rounded_rect(Rect{2.0, 2.0, 156.0, 86.0}, 10.0, 10.0);
            return canvas.take();
        });
        return m_compositor.finish();
    }

    const GPUResources& resources() const override
    {
        return m_compositor.resources();
    }

    bool handle_pointer(const PointerEvent& event) override
    {
        pointers.push_back(event);
        return true;
    }

    bool handle_key(const KeyEvent& event) override
    {
        keys.push_back(event);
        return true;
    }

    bool handle_text_editing(const TextEditingEvent& event) override
    {
        editing.push_back(event);
        return true;
    }

    double card_x = 40.0;
    int frames = 0;
    std::vector<PointerEvent> pointers;
    std::vector<KeyEvent> keys;
    std::vector<TextEditingEvent> editing;

private:
    SurfaceCompositor m_compositor;
};

/** Share of pixels whose colour channels differ by more than @p tolerance. */
double differing(const Image& a, const Image& b, int tolerance)
{
    if (a.width != b.width || a.height != b.height || a.rgba.empty()) {
        return 1.0;
    }
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
        for (std::size_t c = 0; c < 3; ++c) {
            if (std::abs(static_cast<int>(a.rgba[i + c]) - static_cast<int>(b.rgba[i + c])) > tolerance) {
                ++count;
                break;
            }
        }
    }
    return 4.0 * static_cast<double>(count) / static_cast<double>(a.rgba.size());
}

/** An icosphere with the vertex streams of a brain surface. */
struct Sphere
{
    std::vector<float> geometry;
    std::vector<std::uint32_t> colors;
    std::vector<std::uint32_t> annotations;
    std::vector<std::uint32_t> indices;

    explicit Sphere(float radius)
    {
        const float t = (1.f + std::sqrt(5.f)) / 2.f;
        std::vector<Eigen::Vector3f> points = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
        std::vector<std::array<std::uint32_t, 3>> faces = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
        for (int level = 0; level < 3; ++level) {
            std::vector<std::array<std::uint32_t, 3>> finer;
            finer.reserve(faces.size() * 4);
            for (const auto& face : faces) {
                std::array<std::uint32_t, 3> mid{};
                for (std::size_t e = 0; e < 3; ++e) {
                    points.push_back((points[face[e]] + points[face[(e + 1) % 3]]) * 0.5f);
                    mid[e] = static_cast<std::uint32_t>(points.size() - 1);
                }
                finer.push_back({face[0], mid[0], mid[2]});
                finer.push_back({face[1], mid[1], mid[0]});
                finer.push_back({face[2], mid[2], mid[1]});
                finer.push_back({mid[0], mid[1], mid[2]});
            }
            faces = std::move(finer);
        }
        geometry.reserve(points.size() * 6);
        colors.reserve(points.size());
        annotations.reserve(points.size());
        for (const Eigen::Vector3f& point : points) {
            const Eigen::Vector3f n = point.normalized();
            geometry.insert(geometry.end(), {n.x() * radius, n.y() * radius, n.z() * radius, n.x(), n.y(), n.z()});
            const auto red = static_cast<std::uint32_t>(120.f + 135.f * std::clamp(n.x(), 0.f, 1.f));
            colors.push_back(red | (140u << 8) | (110u << 16) | (160u << 24));
            annotations.push_back(0xff2080e0u);
        }
        indices.reserve(faces.size() * 3);
        for (const auto& face : faces) {
            indices.insert(indices.end(), face.begin(), face.end());
        }
    }

    BrainSurfaceStreams streams() const
    {
        BrainSurfaceStreams result;
        result.geometry = {std::as_bytes(std::span(geometry)), 1};
        result.colors = {std::as_bytes(std::span(colors)), 1};
        result.annotations = {std::as_bytes(std::span(annotations)), 1};
        result.indices = {std::as_bytes(std::span(indices)), 1};
        result.index_count = static_cast<std::uint32_t>(indices.size());
        return result;
    }
};

/** Two overlapping spheres with depth: the frame of a brain view for @p target. */
GPUFrame spheres_frame(BrainFrameBuilder& builder, const Sphere& sphere, const GPUFrameTarget& target)
{
    OrbitCamera camera;
    camera.set_scene_size(0.2f);
    const CameraMatrices view = camera.single_view(Eigen::Quaternionf(Eigen::AngleAxisf(0.5f, Eigen::Vector3f::UnitY())), 1.f,
                                                   static_cast<float>(target.pixel_width) / static_cast<float>(target.pixel_height));
    builder.begin(target, Color{20, 20, 30});
    const GPURect pane{0, 0, target.pixel_width, target.pixel_height};
    for (const float shift : {-0.03f, 0.03f}) {
        const Eigen::Matrix4f model = Eigen::Affine3f(Eigen::Translation3f(shift, 0.f, shift)).matrix();
        const Eigen::Matrix4f mvp = target.clip_correction * view.pvm() * model;
        BrainSurfaceUniforms uniforms;
        std::copy(mvp.data(), mvp.data() + 16, uniforms.mvp);
        std::copy(view.eye.data(), view.eye.data() + 3, uniforms.camera_pos);
        const Eigen::Vector3f light = view.eye.normalized();
        std::copy(light.data(), light.data() + 3, uniforms.light_dir);
        builder.draw_surface(shift < 0.f ? 1 : 2, sphere.streams(), BrainShader::Standard, uniforms, pane);
    }
    return builder.finish();
}

//=============================================================================================================

void test_host_on_dummy_driver()
{
    SDLHost::Options options;
    options.title = "test_viz_sdl";
    options.width = 320;
    options.height = 200;
    options.frame_limit = 3;
    Canvas iconCanvas(16.0, 16.0, Color{1, 76, 163});
    options.icon = to_rgba_image(iconCanvas.take());
    SDLHost host(options);
    CHECK(host.is_open());
    if (!host.is_open()) {
        std::fprintf(stderr, "No window: %s\n", host.error().c_str());
        return;
    }
    // The dummy driver has no GPU surface: the software renderer draws
    CHECK(!host.uses_gpu() && host.renderer_name() == "software");
    CHECK(SDLHost::sdl_version().starts_with("3."));

    // Pointer, text and the composition of an input method reach the client in the event loop
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 30.f;
    motion.motion.y = 40.f;
    SDL_PushEvent(&motion);
    static const char kComposing[] = "\xE3\x81\x8B\xE3\x81\xAA"; // かな
    SDL_Event editing{};
    editing.type = SDL_EVENT_TEXT_EDITING;
    editing.edit.text = kComposing;
    editing.edit.start = 1;
    editing.edit.length = 1;
    SDL_PushEvent(&editing);
    static const char kTyped[] = "\xC3\xA9"; // é
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = kTyped;
    SDL_PushEvent(&text);

    CardClient client;
    CHECK(host.run(client) == 3 && client.frames == 3);
    CHECK(client.pointers.size() == 1 && client.pointers.front().x == 30.0 && client.pointers.front().y == 40.0);
    CHECK(client.editing.size() == 1 && client.editing.front().text == kComposing && client.editing.front().cursor == 1 &&
          client.editing.front().selection_length == 1);
    CHECK(client.keys.size() == 1 && client.keys.front().character == U'\u00E9');
    CHECK(host.size().width == 320 && host.size().pixel_width >= 320);

    // Every pointer shape, the clipboard and text input work without a display; the dummy driver may have no
    // clipboard
    for (int shape = 0; shape <= static_cast<int>(CursorShape::SizeDiagonalUp); ++shape) {
        host.set_cursor(static_cast<CursorShape>(shape));
    }
    host.set_clipboard_text("MEG 0113");
    const std::string clipboard = host.clipboard_text();
    CHECK(clipboard.empty() || clipboard == "MEG 0113");
    host.set_text_input(true, Rect{10.0, 10.0, 2.0, 16.0});
    host.set_text_input(false, Rect{});

    // A second window gets frames of its own client
    CardClient detached;
    const int id = host.open_window(detached, "Detached", 200, 120);
    CHECK(id > 0 && host.window_count() == 1 && detached.surface() != nullptr);
    CHECK(host.run(client) == 3 && detached.frames >= 1);
    // Its screen, position and size (T18.12): it goes onto a screen that is connected, not onto one that is gone
    const std::vector<std::string> screens = host.screens();
    const std::optional<WindowPlacement> placed = host.window_placement(id);
    CHECK(placed.has_value() && placed->width > 0 && placed->height > 0);
    if (!screens.empty() && placed) {
        CHECK(std::ranges::find(screens, placed->screen) != screens.end());
        CHECK(host.place_window(id, WindowPlacement{screens.front(), 20, 30, 180, 110}));
        CHECK(host.window_placement(id).has_value() && host.window_placement(id)->screen == screens.front());
    }
    CHECK(!host.place_window(id, WindowPlacement{"No such screen", 0, 0, 100, 100}) && !host.place_window(id + 100, WindowPlacement{}));
    host.close_window(id);
    CHECK(host.window_count() == 0 && detached.surface() == nullptr);
    // Where it was is known until the window goes after the event, so a closed tile's window is remembered
    CHECK(host.window_placement(id).has_value());

    // As a WorkbenchHost: the application draws its menu, the close request may be refused, posted tasks run
    WorkbenchHost& workbench = host;
    CHECK(!workbench.native_menus());
    workbench.set_menus({});
    int asked = 0;
    workbench.set_close_handler([&]() {
        return ++asked >= 2;
    });
    bool posted = false;
    workbench.post([&]() {
        posted = true;
    });
    const std::int64_t before = workbench.frame_count();
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
    CHECK(workbench.run(client, [](std::int64_t) {}) == 3 && asked == 1 && posted);
    CHECK(workbench.frame_count() == before + 3 && workbench.last_frame_ms() >= 0.0);
    // The handler agrees: the loop ends at the request
    SDL_PushEvent(&quit);
    CHECK(workbench.run(client, [](std::int64_t) {}) == 0 && asked == 2);
    // close() ends it without asking, also before the loop
    CHECK(workbench.run(client, [&](std::int64_t) { workbench.close(); }) == 0 && asked == 2);
    workbench.close();
    CHECK(workbench.run(client, [](std::int64_t) {}) == 0);
}

//=============================================================================================================

void test_gpu_preflight_without_device()
{
    CHECK(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "no-such-video", SDL_HINT_OVERRIDE));
    CHECK(SDLOffscreenRenderer::gpu_drivers().empty());
    {
        SDLOffscreenRenderer renderer;
        CHECK(!renderer.is_available() && !renderer.error().empty());
    }
    CHECK(!SDL_WasInit(SDL_INIT_VIDEO));
    CHECK(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    // OpenGL's near and far planes become z = 0 and z = w, without flipping the screen or dividing by w.
    const GPUFrameTarget target = SDLOffscreenRenderer::frame_target(12, 8, 1.5);
    CHECK(target.pixel_width == 12 && target.pixel_height == 8 && target.device_pixel_ratio == 1.5);
    CHECK(target.clip_correction * Eigen::Vector4f(1, -1, -2, 2) == Eigen::Vector4f(1, -1, 0, 2));
    CHECK(target.clip_correction * Eigen::Vector4f(-1, 1, 2, 2) == Eigen::Vector4f(-1, 1, 2, 2));

    GPUResources resources;
    GPUFrame frame;
    frame.pixel_width = target.pixel_width;
    frame.pixel_height = target.pixel_height;
    frame.passes.resize(2);
    const auto draw = [&](int pass, const std::string& shader) {
        GPUPipeline pipeline;
        pipeline.shader = shader;
        frame.passes[pass].draws.emplace_back().pipeline = resources.create_pipeline(pipeline);
    };
    draw(0, "channeldata");
    draw(0, "missing-surface");
    draw(1, "missing-overlay");
    draw(1, "missing-surface");
    CHECK((SDLOffscreenRenderer::missing_shaders(frame, resources) == std::vector<std::string>{"missing-surface", "missing-overlay"}));
    resources.release(frame.passes[1].draws.front().pipeline);
    CHECK(SDLOffscreenRenderer::missing_shaders(frame, resources) == std::vector<std::string>{"missing-surface"});

    // SDL's driver hint takes precedence even over a named device. The failed renderer must remain safe to use.
    CHECK(SDL_SetHintWithPriority(SDL_HINT_GPU_DRIVER, "no-such-gpu", SDL_HINT_OVERRIDE));
    CHECK(SDLOffscreenRenderer::gpu_drivers().empty());
    {
        SDLOffscreenRenderer renderer;
        CHECK(!renderer.is_available() && renderer.backend_name().empty() && !renderer.error().empty());
        renderer.set_fonts(FontLibrary::shared());
        CHECK(!renderer.render(frame, resources));
        CHECK(renderer.redrawn().empty() && renderer.download().rgba.empty());
    }
    SDL_ResetHint(SDL_HINT_GPU_DRIVER);
    CHECK(!SDL_WasInit(SDL_INIT_VIDEO));
}

//=============================================================================================================

void test_gpu_damage(SDLOffscreenRenderer& renderer)
{
    GPUResources resources;
    GPUFrame frame;
    CHECK(renderer.download().rgba.empty());
    CHECK(!renderer.render(frame, resources) && renderer.redrawn().empty());

    // A clear clipped at the top left must leave every other pixel of the old target intact.
    const Color base{17, 53, 211};
    const Color patch{203, 91, 7};
    frame.pixel_width = 7;
    frame.pixel_height = 5;
    frame.passes.emplace_back().clear_color = base;
    CHECK(renderer.render(frame, resources));
    frame.passes.front().clear_color = patch;
    frame.damage = std::vector<GPURect>{{-1, -2, 4, 4}, {7, 0, 1, 1}};
    CHECK(renderer.render(frame, resources));
    CHECK((renderer.redrawn() == std::vector<GPURect>{{0, 0, 3, 2}}));
    const auto check_pixels = [&](int patchWidth, int patchHeight) {
        Image expected = Image::transparent(frame.pixel_width, frame.pixel_height);
        for (int y = 0; y < frame.pixel_height; ++y) {
            for (int x = 0; x < frame.pixel_width; ++x) {
                expected.set_pixel(x, y, x < patchWidth && y < patchHeight ? patch : base);
            }
        }
        const Image actual = renderer.download();
        CHECK(actual.width == expected.width && actual.height == expected.height && actual.rgba == expected.rgba);
    };
    check_pixels(3, 2);

    // No previous pixels survive a resize, even if the producer reports no damage.
    frame.pixel_width = 5;
    frame.damage->clear();
    CHECK(renderer.render(frame, resources));
    CHECK((renderer.redrawn() == std::vector<GPURect>{{0, 0, 5, 5}}));
    check_pixels(5, 5);
}

//=============================================================================================================

void test_gpu_renderer_matches_software(const std::string& driver)
{
    {
        SDLOffscreenRenderer renderer(driver);
        if (!renderer.is_available()) {
            std::printf("SKIP gpu_renderer_matches_software on %s: no GPU device (%s)\n", driver.c_str(), renderer.error().c_str());
            return;
        }
        std::printf("gpu_renderer_matches_software on %s\n", renderer.backend_name().c_str());
        CHECK(renderer.backend_name().starts_with(driver + "/"));
        test_gpu_damage(renderer);

        // Composed layers at twice the pixel density: the same pixels as the software renderer
        CardClient client;
        renderer.set_fonts(FontLibrary::shared());
        SoftwareRenderer software;
        software.set_fonts(FontLibrary::shared());
        const GPUFrameTarget target = SDLOffscreenRenderer::frame_target(640, 400, 2.0);
        GPUFrame frame = client.frame(target);
        CHECK(SDLOffscreenRenderer::missing_shaders(frame, client.resources()).empty());
        CHECK(renderer.render(frame, client.resources()));
        CHECK(renderer.redrawn().size() == 1 && (renderer.redrawn().front() == GPURect{0, 0, 640, 400}));
        Image gpu = renderer.download();
        CHECK(gpu.width == 640 && gpu.height == 400);
        CHECK(differing(gpu, software.render(frame, client.resources()), 2) < 0.002);

        // An unchanged frame draws nothing; a moved card only its old and new pixels, and the result still equals
        // a whole software repaint
        frame = client.frame(target);
        CHECK(renderer.render(frame, client.resources()) && renderer.redrawn().empty());
        client.card_x = 90.0;
        frame = client.frame(target);
        CHECK(renderer.render(frame, client.resources()));
        CHECK(renderer.redrawn().size() == 1 && renderer.redrawn().front().width < 640 && renderer.redrawn().front().y == 160);
        gpu = renderer.download();
        CHECK(differing(gpu, software.render(frame, client.resources()), 2) < 0.002);
    }
    {
        // Meshes with depth: two lit spheres, one partly behind the other
        const Sphere sphere(0.05f);
        BrainFrameBuilder gpuBuilder;
        BrainFrameBuilder softwareBuilder;
        SDLOffscreenRenderer renderer(driver);
        GPUFrameTarget plain;
        plain.pixel_width = 320;
        plain.pixel_height = 240;
        const GPUFrame frame = spheres_frame(gpuBuilder, sphere, SDLOffscreenRenderer::frame_target(320, 240, 1.0));
        CHECK(renderer.render(frame, gpuBuilder.resources()));
        const Image gpu = renderer.download();
        SoftwareRenderer software;
        const Image reference = software.render(spheres_frame(softwareBuilder, sphere, plain), softwareBuilder.resources());
        // Rasterization rules differ along the silhouettes only
        CHECK(differing(gpu, reference, 24) < 0.02);
        CHECK(differing(gpu, Image::transparent(320, 240), 24) > 0.1);
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    // test_viz_sdl runs the host on the dummy video driver, test_viz_sdl --gpu the renderer on every GPU driver of
    // the platform: Metal; Direct3D 12 and Vulkan on Windows; Vulkan on Linux
    if (argc > 1 && std::string(argv[1]) == "--gpu") {
        const std::vector<std::string> drivers = SDLOffscreenRenderer::gpu_drivers();
        if (drivers.empty()) {
            std::printf("SKIP gpu_renderer_matches_software: no SDL GPU driver usable here\n");
        }
        for (const std::string& driver : drivers) {
            test_gpu_renderer_matches_software(driver);
        }
        // SDL's own choice, as SDLHost makes it: Metal, else Direct3D 12, else Vulkan
        CHECK(drivers.empty() || SDLOffscreenRenderer().backend_name().starts_with(drivers.front() + "/") || !SDLOffscreenRenderer().is_available());
    } else {
        test_gpu_preflight_without_device();
        test_host_on_dummy_driver();
    }
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All SDL backend tests passed\n");
    return 0;
}
