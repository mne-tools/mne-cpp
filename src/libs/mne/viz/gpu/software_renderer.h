//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     software_renderer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    SoftwareRenderer executes a GPUFrame on the CPU, without a GPU or a window system.
 *
 * The software backend of the GPU frame description: it rasterizes the draws of a GPUFrame into an RGBA image with
 * depth testing, culling and blending, and runs C++ implementations of the shaders, so views render headless, e.g.
 * for golden-image tests, command-line tools or a host without GPU access.
 */

#ifndef VIZ_SOFTWARE_RENDERER_H
#define VIZ_SOFTWARE_RENDERER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "gpu_frame.h"
#include "../viz_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class FontSource;

/**
 * @brief The uniform blocks and textures of a draw as a software shader reads them.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT SoftwareBindings
{
public:
    /** Most vertex attributes a software shader reads. */
    static constexpr int kMaxAttributes = 8;

    /** Most floats a software vertex shader passes to the fragment shader. */
    static constexpr int kMaxVaryings = 24;

    //=========================================================================================================
    /**
     * @param[in] binding   Binding number of the uniform block.
     *
     * @return The block as @p T, the bytes missing from the draw's block (or of a missing block) zero.
     */
    template<typename T>
    T uniforms(int binding) const
    {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        copy_uniforms(binding, &value, sizeof(T));
        return value;
    }

    //=========================================================================================================
    /**
     * Samples a texture with clamp-to-edge addressing and the texture's filter.
     *
     * @param[in] binding   Binding number of the sampler.
     * @param[in] uv        Texture coordinates, (0, 0) at the top left of the image.
     *
     * @return RGBA from 0 to 1, or transparent black for a missing texture.
     */
    Eigen::Vector4f sample(int binding, const Eigen::Vector2f& uv) const;

    //=========================================================================================================
    /**
     * Samples a mip level of a texture, as GLSL's textureLod(): the levels halve the size (at least one texel),
     * each texel the mean of the base texels it covers; a fractional level blends the two levels around it.
     *
     * @param[in] binding   Binding number of the sampler.
     * @param[in] uv        Texture coordinates, (0, 0) at the top left of the image.
     * @param[in] level     Mip level; 0 is the image, levels beyond the last one sample the last one.
     *
     * @return RGBA from 0 to 1, or transparent black for a missing texture.
     *
     * @since 3.0.0
     */
    Eigen::Vector4f sample_level(int binding, const Eigen::Vector2f& uv, float level) const;

private:
    friend class SoftwareRenderer;

    struct BoundTexture
    {
        int binding = 0;
        const Image* image = nullptr;
        bool linear = true;
    };

    void copy_uniforms(int binding, void* target, std::size_t size) const;

    const GPUDraw* m_draw = nullptr;
    std::vector<BoundTexture> m_textures;
};

/** The vertex attributes of one vertex, indexed by shader location; absent attributes are (0, 0, 0, 1). */
using SoftwareAttributes = std::array<Eigen::Vector4f, SoftwareBindings::kMaxAttributes>;

/** The values a software vertex shader passes to the fragment shader, interpolated across a primitive. */
using SoftwareVaryings = std::array<float, SoftwareBindings::kMaxVaryings>;

/**
 * @brief Where a fragment lies.
 *
 * @since 3.0.0
 */
struct SoftwareFragment
{
    Eigen::Vector2f position = Eigen::Vector2f::Zero(); /**< Pixel centre in target pixels, origin at the top left. */
    float depth = 0.f;                                  /**< Depth from 0 (near) to 1 (far). */
    bool front_facing = true;                           /**< Whether the triangle faces the viewer; true for lines. */
};

/**
 * @brief A shader of the software backend: the C++ counterpart of a GLSL vertex and fragment shader pair.
 *
 * @since 3.0.0
 */
struct SoftwareShader
{
    /** Number of varyings the vertex shader writes. */
    int varying_count = 0;

    /** Computes the clip-space position of a vertex and its varyings. */
    std::function<Eigen::Vector4f(const SoftwareAttributes& attributes, const SoftwareBindings& bindings, SoftwareVaryings& out)> vertex;

    /** Computes the RGBA colour (0 to 1, not premultiplied) of a fragment, or nothing to discard it. */
    std::function<std::optional<Eigen::Vector4f>(const SoftwareVaryings& in, const SoftwareFragment& fragment, const SoftwareBindings& bindings)>
        fragment;
};

/**
 * @brief Executes a GPUFrame on the CPU.
 *
 * Triangles are rasterized with perspective-correct varyings, near- and far-plane clipping, depth testing and face
 * culling; lines and points are one pixel wide, as on the GPU backends. Figure textures are rasterized with
 * to_raster(). The shaders of the views in mne_scene are registered on construction; set_shader() adds others.
 * Draws whose shader is unknown are skipped.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT SoftwareRenderer
{
public:
    //=========================================================================================================
    /**
     * Creates a renderer with the shaders of the views in mne_scene.
     */
    SoftwareRenderer();

    //=========================================================================================================
    /**
     * Adds or replaces a shader.
     *
     * @param[in] id       Shader id the pipelines refer to.
     * @param[in] shader   Implementation.
     */
    void set_shader(const std::string& id, SoftwareShader shader);

    //=========================================================================================================
    /**
     * @param[in] id   Shader id.
     *
     * @return Whether a shader with the id is registered.
     */
    bool has_shader(const std::string& id) const;

    //=========================================================================================================
    /**
     * Renders a whole frame, whatever its damage.
     *
     * @param[in] frame       Passes and draws.
     * @param[in] resources   Buffers, textures and pipelines the frame refers to.
     *
     * @return The target image, frame.pixel_width x frame.pixel_height, not premultiplied.
     */
    Image render(const GPUFrame& frame, const GPUResources& resources);

    //=========================================================================================================
    /**
     * Renders a frame into the image of the previous one, drawing only the pixels of its damage
     * (GPUFrame::damage): they are cleared as the passes clear and every draw is clipped to them. The whole frame
     * is drawn when it has no damage, on the first call and when the size changed. Frames passed
     * to one renderer must come from one producer, as the texture cache is keyed by its handles too.
     *
     * @param[in] frame       Passes and draws.
     * @param[in] resources   Buffers, textures and pipelines the frame refers to.
     *
     * @return The target image, kept by the renderer until the next call; redrawn() tells which pixels changed.
     *
     * @since 3.0.0
     */
    const Image& redraw(const GPUFrame& frame, const GPUResources& resources);

    //=========================================================================================================
    /**
     * @return The rectangles the last redraw() or render() drew, e.g. to upload only those to a texture; empty
     *         when nothing was drawn.
     *
     * @since 3.0.0
     */
    const std::vector<GPURect>& redrawn() const
    {
        return m_redrawn;
    }

    //=========================================================================================================
    /**
     * Sets the fonts figure textures draw their text with; by default they use the bitmap font of to_raster().
     *
     * @param[in] fonts   Fonts, e.g. FontLibrary::shared(); nullptr restores the bitmap font.
     *
     * @since 3.0.0
     */
    void set_fonts(std::shared_ptr<const FontSource> fonts);

    //=========================================================================================================
    /**
     * Sets how many threads draw large regions (in horizontal bands, each running all draws clipped to it) and
     * rasterize changed figure textures. Shaders therefore run on several threads at once and must not change
     * shared state. The result does not depend on the count.
     *
     * @param[in] threads   Most bands; 0 (the default) for one per worker of ThreadPool::global(), at most 8; 1 draws on the caller's
     *                      thread.
     *                      The bands run on mne::ThreadPool::global().
     *
     * @since 3.0.0
     */
    void set_threads(int threads)
    {
        m_threads = std::max(threads, 0);
    }

private:
    struct CachedTexture
    {
        std::uint64_t revision = 0;
        Image image;
    };

    struct Target;

    /** Colour and depth of one band of a region, reused across frames. */
    struct Scratch
    {
        std::vector<Eigen::Vector4f> color;
        std::vector<float> depth;
    };

    const Image* texture_image(GpuHandle handle, const GPUTexture& texture);
    const Image* cached_image(GpuHandle handle) const;
    const Image* overlay_image(const GPUDraw& draw, const GPUPipeline& pipeline, const GPUResources& resources, const GPURect& viewport) const;
    void prepare_textures(const GPUFrame& frame, const GPUResources& resources, const std::vector<GPURect>& regions);
    void draw_region(const GPUFrame& frame, const GPUResources& resources, const GPURect& region);
    void draw_band(const GPUFrame& frame, const GPUResources& resources, const GPURect& region, Scratch& scratch) const;
    void draw(Target& target, const GPUDraw& draw, const GPUResources& resources) const;
    std::size_t thread_count() const;
    void run_parallel(std::size_t count, const std::function<void(std::size_t)>& work) const;

    std::map<std::string, SoftwareShader> m_shaders;
    std::map<GpuHandle, CachedTexture> m_textures;
    std::shared_ptr<const FontSource> m_fonts;
    Image m_image;                  /**< The target as of the last frame. */
    bool m_imageValid = false;      /**< Whether m_image holds the last frame, so damage applies. */
    std::vector<GPURect> m_redrawn; /**< What the last call drew. */
    std::vector<Scratch> m_scratch; /**< One per band. */
    int m_threads = 0;              /**< Threads for bands and figure textures; 0 for one per worker of the global pool, up to 8. */
};

//=============================================================================================================
/**
 * Rasterizes a figure on a transparent ground, with the opacity of every pixel.
 *
 * to_raster() draws on an opaque ground; the figure is drawn on black and on white and the opacity follows from
 * the difference.
 *
 * @param[in] list    Figure; its background, if any, is drawn too.
 * @param[in] scale   Image pixels per figure pixel.
 * @param[in] fonts   Fonts of the text (RasterOptions::fonts); nullptr for the bitmap font.
 *
 * @return The RGBA image, not premultiplied.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Image to_rgba_image(const DisplayList& list, double scale = 1.0, const FontSource* fonts = nullptr);

} // namespace mne::viz

#endif // VIZ_SOFTWARE_RENDERER_H
