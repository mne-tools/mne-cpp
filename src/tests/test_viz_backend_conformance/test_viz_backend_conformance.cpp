//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_backend_conformance.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Checks that every shader of mne_viz draws the same with every renderer: the software renderer, SDL GPU
 *           (Metal, Direct3D 12, Vulkan where a device exists) and QRhi offscreen draw the conformance scenes, and
 *           their images agree within the tolerances of the scenes; the SDL and QRhi shaders bind the same resources.
 *
 * MNE_CONFORMANCE_IMAGES=<directory> writes every image as PNG, for looking at a difference. With --bench it runs the
 * Qt vs SDL3 benchmark instead (backend_bench.h, D65).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/backend_conformance.h"
#include "backend_bench.h"
#include "conformance_renderers.h"
#include <mne/base/raster_image.h>
#include <mne/viz/gpu/software_renderer.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================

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

using backend_conformance::Difference;
using backend_conformance::SceneSpec;
using backend_conformance::Tolerance;
using mne::viz::Image;

/** Writes an image as PNG into MNE_CONFORMANCE_IMAGES, if set. */
void dump(const Image& image, const std::string& scene, const std::string& renderer)
{
    const char* directory = std::getenv("MNE_CONFORMANCE_IMAGES");
    if (!directory || image.rgba.empty()) {
        return;
    }
    mne::RasterImage rgb(image.width, image.height);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const mne::viz::Color c = image.pixel(x, y);
            rgb.set_pixel(x, y, {c.r, c.g, c.b});
        }
    }
    std::string name = scene + "_" + renderer + ".png";
    std::replace_if(name.begin(), name.end(), [](char c) { return c == ' ' || c == '/'; }, '_');
    std::filesystem::create_directories(directory);
    if (!rgb.save_png(std::filesystem::path(directory) / name)) {
        std::fprintf(stderr, "could not write %s\n", name.c_str());
    }
}

/** Compares two images within a tolerance and reports the result. */
bool within(const Image& image, const Image& reference, const Tolerance& tolerance, const std::string& label)
{
    const Difference difference = backend_conformance::compare(image, reference, tolerance.channel);
    const bool ok = difference.share <= tolerance.share;
    std::printf("  %-44s %6.3f %% of the pixels differ by more than %2d (allowed %.3f %%), largest %3d, mean %.3f%s\n", label.c_str(),
                100.0 * difference.share, tolerance.channel, 100.0 * tolerance.share, difference.largest, difference.mean, ok ? "" : "  FAILED");
    if (!ok) {
        std::printf("    allowed for: %s\n", tolerance.why);
    }
    return ok;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 1 && std::string_view(argv[1]) == "--bench") {
        return run_backend_bench(argc, argv);
    }
    std::vector<std::string> skipped;
    std::vector<ConformanceRenderer> renderers = sdl_renderers(skipped);
    for (ConformanceRenderer& renderer : qt_renderers(skipped)) {
        renderers.push_back(std::move(renderer));
    }
    for (const std::string& reason : skipped) {
        std::printf("SKIP %s\n", reason.c_str());
    }
    std::printf("Renderers: software");
    for (const ConformanceRenderer& renderer : renderers) {
        std::printf(", %s", renderer.name.c_str());
    }
    std::printf("\n");

    // The SDL and QRhi shaders come from one GLSL source through two compilers: they bind the same resources
    for (const std::string& problem : compare_shader_resources(skipped)) {
        std::fprintf(stderr, "shader resources: %s\n", problem.c_str());
        ++g_failures;
    }

    std::vector<std::string> covered;
    for (const SceneSpec& spec : backend_conformance::scenes()) {
        std::printf("%s\n", spec.name.c_str());
        mne::viz::GPUFrameTarget plain;
        plain.pixel_width = backend_conformance::kWidth;
        plain.pixel_height = backend_conformance::kHeight;
        const auto softwareScene = spec.make();
        const mne::viz::GPUFrame softwareFrame = softwareScene->frame(plain);
        // Renderers keep their textures and GPU objects by the handles of one producer: a new one per scene
        mne::viz::SoftwareRenderer software;
        for (const std::string& shader : spec.shaders) {
            CHECK(software.has_shader(shader));
            covered.push_back(shader);
        }
        const Image reference = software.render(softwareFrame, softwareScene->resources());
        dump(reference, spec.name, "software");
        // The scene draws something, so an empty image cannot pass
        std::printf("  software draws %.1f %% of the pixels\n", 100.0 * backend_conformance::drawn_share(reference));
        CHECK(backend_conformance::drawn_share(reference) > 0.02);

        std::vector<std::pair<std::string, Image>> images;
        for (const ConformanceRenderer& renderer : renderers) {
            renderer.reset();
            const auto scene = spec.make();
            const mne::viz::GPUFrame frame = scene->frame(renderer.target(backend_conformance::kWidth, backend_conformance::kHeight, 1.0));
            const std::vector<std::string> missing = renderer.missing_shaders(frame, scene->resources());
            for (const std::string& problem : missing) {
                std::fprintf(stderr, "  %s: %s\n", renderer.name.c_str(), problem.c_str());
            }
            CHECK(missing.empty());
            const Image image = renderer.render(frame, scene->resources());
            dump(image, spec.name, renderer.name);
            CHECK(backend_conformance::drawn_share(image) > 0.02);
            CHECK(within(image, reference, spec.gpu, renderer.name + " vs software"));
            images.emplace_back(renderer.name, image);
        }
        for (std::size_t a = 0; a < images.size(); ++a) {
            for (std::size_t b = a + 1; b < images.size(); ++b) {
                CHECK(within(images[a].second, images[b].second, spec.between, images[a].first + " vs " + images[b].first));
            }
        }
    }

    // Every precompiled shader of the SDL backend is drawn by a scene
    std::sort(covered.begin(), covered.end());
    for (const char* shader : {"anatomical", "channeldata", "dipole", "electrode", "holographic", "overlay", "screen_overlay", "shownormals", "slice",
                               "standard", "video_decal", "video_decal_depth", "video_overlay"}) {
        CHECK(std::binary_search(covered.begin(), covered.end(), std::string(shader)));
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All conformance checks passed with %zu GPU renderer(s)\n", renderers.size());
    return 0;
}
