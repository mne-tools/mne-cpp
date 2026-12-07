//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     software_renderer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    SoftwareRenderer definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "software_renderer.h"
#include "detail/software_shaders.h"
#include "../figures/font_source.h"
#include "../figures/raster_renderer.h"

#include <mne/base/thread_pool.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <thread>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC HELPERS
//=============================================================================================================

namespace
{

/** A vertex after the vertex shader. */
struct ShadedVertex
{
    Eigen::Vector4f clip = Eigen::Vector4f::Zero();
    SoftwareVaryings varyings{};
};

/** A vertex in target pixels. */
struct ScreenVertex
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float inv_w = 1.f;
    const SoftwareVaryings* varyings = nullptr;
};

/** Pixel rectangle [x0, x1) x [y0, y1). */
struct PixelRect
{
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
};

// Copies an image onto the target region (origin ox, oy, width) at the viewport's position, inside the clip,
// blending by its alpha
void blit(std::vector<Eigen::Vector4f>& color, int ox, int oy, int width, const Image& image, const GPURect& viewport, const PixelRect& clip, bool blend)
{
    for (int y = clip.y0; y < clip.y1; ++y) {
        const std::uint8_t* src =
            image.rgba.data() + (static_cast<std::size_t>(y - viewport.y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(clip.x0 - viewport.x)) * 4;
        Eigen::Vector4f* dst = color.data() + static_cast<std::size_t>(y - oy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(clip.x0 - ox);
        for (int x = clip.x0; x < clip.x1; ++x, src += 4, ++dst) {
            if (blend && src[3] == 0) {
                continue;
            }
            const float a = static_cast<float>(src[3]) / 255.f;
            const Eigen::Vector4f c(static_cast<float>(src[0]) / 255.f, static_cast<float>(src[1]) / 255.f, static_cast<float>(src[2]) / 255.f, a);
            if (!blend || src[3] == 255) {
                *dst = c;
            } else {
                dst->head<3>() = c.head<3>() * a + dst->head<3>() * (1.f - a);
                dst->w() = a + dst->w() * (1.f - a);
            }
        }
    }
}

// Fills the clip with the single texel of an image, blending by its alpha
void fill(std::vector<Eigen::Vector4f>& color, int ox, int oy, int width, const Image& image, const PixelRect& clip, bool blend)
{
    const float a = static_cast<float>(image.rgba[3]) / 255.f;
    const Eigen::Vector4f c(static_cast<float>(image.rgba[0]) / 255.f, static_cast<float>(image.rgba[1]) / 255.f, static_cast<float>(image.rgba[2]) / 255.f, a);
    if (blend && a <= 0.f) {
        return;
    }
    for (int y = clip.y0; y < clip.y1; ++y) {
        Eigen::Vector4f* dst = color.data() + static_cast<std::size_t>(y - oy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(clip.x0 - ox);
        for (int x = clip.x0; x < clip.x1; ++x, ++dst) {
            if (!blend || a >= 1.f) {
                *dst = c;
            } else {
                dst->head<3>() = c.head<3>() * a + dst->head<3>() * (1.f - a);
                dst->w() = a + dst->w() * (1.f - a);
            }
        }
    }
}

ShadedVertex mix(const ShadedVertex& a, const ShadedVertex& b, float t, int varyingCount)
{
    ShadedVertex out;
    out.clip = a.clip + t * (b.clip - a.clip);
    for (int i = 0; i < varyingCount; ++i) {
        out.varyings[static_cast<std::size_t>(i)] = a.varyings[static_cast<std::size_t>(i)] + t * (b.varyings[static_cast<std::size_t>(i)] - a.varyings[static_cast<std::size_t>(i)]);
    }
    return out;
}

/** Signed distance of a clip-space vertex to the near (z = -w) or far (z = w) plane; inside where >= 0. */
float plane_distance(const Eigen::Vector4f& clip, bool nearPlane)
{
    return nearPlane ? clip.w() + clip.z() : clip.w() - clip.z();
}

/** Clips a convex polygon against the near and far planes (Sutherland-Hodgman). */
std::vector<ShadedVertex> clip_polygon(std::vector<ShadedVertex> polygon, int varyingCount)
{
    for (const bool nearPlane : {true, false}) {
        std::vector<ShadedVertex> out;
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const ShadedVertex& a = polygon[i];
            const ShadedVertex& b = polygon[(i + 1) % polygon.size()];
            const float da = plane_distance(a.clip, nearPlane);
            const float db = plane_distance(b.clip, nearPlane);
            if (da >= 0.f) {
                out.push_back(a);
            }
            if ((da >= 0.f) != (db >= 0.f)) {
                out.push_back(mix(a, b, da / (da - db), varyingCount));
            }
        }
        polygon = std::move(out);
        if (polygon.size() < 3) {
            return {};
        }
    }
    return polygon;
}

float edge(float ax, float ay, float bx, float by, float px, float py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

/** Whether an edge of a triangle with positive edge() area is a top or left edge (the fill rule's tie-break). */
bool top_left(const ScreenVertex& a, const ScreenVertex& b)
{
    return (a.y == b.y && b.x > a.x) || b.y < a.y;
}

Eigen::Vector4f fetch(const GPUBuffer& buffer, std::size_t offset, GPUVertexFormat format)
{
    Eigen::Vector4f value(0.f, 0.f, 0.f, 1.f);
    const auto read = [&](std::size_t count) {
        if (offset + count * sizeof(float) > buffer.data.size()) {
            return;
        }
        float components[4] = {};
        std::memcpy(components, buffer.data.data() + offset, count * sizeof(float));
        for (std::size_t i = 0; i < count; ++i) {
            value[static_cast<Eigen::Index>(i)] = components[i];
        }
    };
    switch (format) {
        case GPUVertexFormat::Float:
            read(1);
            break;
        case GPUVertexFormat::Float2:
            read(2);
            break;
        case GPUVertexFormat::Float3:
            read(3);
            break;
        case GPUVertexFormat::Float4:
            read(4);
            break;
        case GPUVertexFormat::UNormByte4:
            if (offset + 4 <= buffer.data.size()) {
                for (Eigen::Index i = 0; i < 4; ++i) {
                    value[i] = static_cast<float>(std::to_integer<int>(buffer.data[offset + static_cast<std::size_t>(i)])) / 255.f;
                }
            }
            break;
    }
    return value;
}

std::uint32_t index_at(const GPUBuffer* indices, std::uint32_t position)
{
    if (!indices) {
        return position;
    }
    if (indices->usage == GPUBufferUsage::Index16) {
        std::uint16_t index = 0;
        if (std::size_t{position} * 2 + 2 <= indices->data.size()) {
            std::memcpy(&index, indices->data.data() + std::size_t{position} * 2, 2);
        }
        return index;
    }
    std::uint32_t index = 0;
    if (std::size_t{position} * 4 + 4 <= indices->data.size()) {
        std::memcpy(&index, indices->data.data() + std::size_t{position} * 4, 4);
    }
    return index;
}

std::uint8_t to_byte(float value)
{
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.f, 1.f) * 255.f));
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void SoftwareBindings::copy_uniforms(int binding, void* target, std::size_t size) const
{
    if (!m_draw) {
        return;
    }
    for (const GPUUniformBlock& block : m_draw->uniforms) {
        if (block.binding == binding) {
            std::memcpy(target, block.data.data(), std::min(size, block.data.size()));
            return;
        }
    }
}

//=============================================================================================================

Eigen::Vector4f SoftwareBindings::sample(int binding, const Eigen::Vector2f& uv) const
{
    return sample_level(binding, uv, 0.f);
}

//=============================================================================================================

Eigen::Vector4f SoftwareBindings::sample_level(int binding, const Eigen::Vector2f& uv, float level) const
{
    const auto bound = std::find_if(m_textures.begin(), m_textures.end(), [binding](const BoundTexture& t) {
        return t.binding == binding;
    });
    if (bound == m_textures.end() || !bound->image || bound->image->width <= 0 || bound->image->height <= 0) {
        return Eigen::Vector4f::Zero();
    }
    const Image& image = *bound->image;
    const std::uint8_t* rgba = image.rgba.data();
    const auto base = [&image, rgba](int x, int y) -> Eigen::Vector4f {
        const std::uint8_t* c = rgba + (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4;
        return Eigen::Vector4f(c[0], c[1], c[2], c[3]) / 255.f;
    };
    // Mip level n halves the size n times (at least one texel); its texels are box averages of the base texels
    int top = 0;
    while ((image.width >> (top + 1)) > 0 || (image.height >> (top + 1)) > 0) {
        ++top;
    }
    const auto at_level = [&](int n) -> Eigen::Vector4f {
        const int width = std::max(image.width >> n, 1);
        const int height = std::max(image.height >> n, 1);
        const auto texel = [&](int x, int y) -> Eigen::Vector4f {
            x = std::clamp(x, 0, width - 1);
            y = std::clamp(y, 0, height - 1);
            if (n == 0) {
                return base(x, y);
            }
            const int x0 = x * image.width / width;
            const int x1 = std::max((x + 1) * image.width / width, x0 + 1);
            const int y0 = y * image.height / height;
            const int y1 = std::max((y + 1) * image.height / height, y0 + 1);
            Eigen::Vector4f sum = Eigen::Vector4f::Zero();
            for (int by = y0; by < y1; ++by) {
                for (int bx = x0; bx < x1; ++bx) {
                    sum += base(bx, by);
                }
            }
            return sum / static_cast<float>((x1 - x0) * (y1 - y0));
        };
        const float u = uv.x() * static_cast<float>(width);
        const float v = uv.y() * static_cast<float>(height);
        if (!bound->linear) {
            return texel(static_cast<int>(std::floor(u)), static_cast<int>(std::floor(v)));
        }
        const float x = u - 0.5f;
        const float y = v - 0.5f;
        const int x0 = static_cast<int>(std::floor(x));
        const int y0 = static_cast<int>(std::floor(y));
        const float fx = x - static_cast<float>(x0);
        const float fy = y - static_cast<float>(y0);
        const Eigen::Vector4f upper = (1.f - fx) * texel(x0, y0) + fx * texel(x0 + 1, y0);
        const Eigen::Vector4f lower = (1.f - fx) * texel(x0, y0 + 1) + fx * texel(x0 + 1, y0 + 1);
        return (1.f - fy) * upper + fy * lower;
    };
    const float clamped = std::clamp(level, 0.f, static_cast<float>(top));
    const int below = static_cast<int>(std::floor(clamped));
    const float fraction = clamped - static_cast<float>(below);
    if (fraction <= 0.f || below >= top) {
        return at_level(below);
    }
    return (1.f - fraction) * at_level(below) + fraction * at_level(below + 1);
}

//=============================================================================================================

/** The region of the target a frame is drawn in: its colour and depth, the rest of the target is not touched. */
struct SoftwareRenderer::Target
{
    int width = 0;                                 /**< Width of the whole target. */
    int height = 0;                                /**< Height of the whole target. */
    GPURect region;                                /**< The pixels drawn, inside the target. */
    std::vector<Eigen::Vector4f>* color = nullptr; /**< Colour of the region, row by row. */
    std::vector<float>* depth = nullptr;           /**< Depth of the region, made by the first draw that uses it. */

    std::size_t index(int x, int y) const
    {
        return static_cast<std::size_t>(y - region.y) * static_cast<std::size_t>(region.width) + static_cast<std::size_t>(x - region.x);
    }
};

//=============================================================================================================

SoftwareRenderer::SoftwareRenderer()
{
    detail::register_builtin_software_shaders(*this);
}

//=============================================================================================================

void SoftwareRenderer::set_shader(const std::string& id, SoftwareShader shader)
{
    m_shaders[id] = std::move(shader);
}

//=============================================================================================================

bool SoftwareRenderer::has_shader(const std::string& id) const
{
    return m_shaders.contains(id);
}

//=============================================================================================================

const Image* SoftwareRenderer::texture_image(GpuHandle handle, const GPUTexture& texture)
{
    CachedTexture& cached = m_textures[handle];
    if (cached.revision != texture.revision || cached.image.width != texture.pixel_width()) {
        if (const Image* image = std::get_if<Image>(&texture.content)) {
            cached.image = *image;
        } else {
            cached.image = to_rgba_image(std::get<DisplayList>(texture.content), texture.scale, m_fonts.get());
        }
        cached.revision = texture.revision;
    }
    return &cached.image;
}

//=============================================================================================================

void SoftwareRenderer::set_fonts(std::shared_ptr<const FontSource> fonts)
{
    if (fonts != m_fonts) {
        m_fonts = std::move(fonts);
        m_textures.clear();
    }
}

//=============================================================================================================

const Image* SoftwareRenderer::cached_image(GpuHandle handle) const
{
    const auto found = m_textures.find(handle);
    return found != m_textures.end() ? &found->second.image : nullptr;
}

//=============================================================================================================

const Image* SoftwareRenderer::overlay_image(const GPUDraw& draw, const GPUPipeline& pipeline, const GPUResources& resources, const GPURect& viewport) const
{
    // Only the full-viewport quad of the screen overlay, sampled one to one
    static constexpr std::array<float, 16> kOverlayQuad = {-1.f, 1.f, 0.f, 0.f, -1.f, -1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 1.f, -1.f, 1.f, 1.f};
    if (pipeline.shader != "screen_overlay" || pipeline.topology != GPUTopology::TriangleStrip || draw.count != 4 || draw.first != 0 ||
        draw.index_buffer != 0 || draw.instance_count != 1 || draw.vertex_buffers.size() != 1 || draw.textures.size() != 1 ||
        (pipeline.blend != GPUBlend::Alpha && pipeline.blend != GPUBlend::None) || !pipeline.color_write || pipeline.depth_test) {
        return nullptr;
    }
    const GPUBuffer* quad = resources.buffer(draw.vertex_buffers.front());
    if (!quad || quad->data.size() != sizeof(kOverlayQuad)) {
        return nullptr;
    }
    std::array<float, 16> corners{};
    std::memcpy(corners.data(), quad->data.data(), sizeof(corners));
    if (corners != kOverlayQuad) {
        return nullptr;
    }
    const GPUTexture* texture = resources.texture(draw.textures.front().texture);
    if (!texture) {
        return nullptr;
    }
    const Image* image = cached_image(draw.textures.front().texture);
    const bool pixelForPixel = image && image->width == viewport.width && image->height == viewport.height;
    const bool solid = image && image->width == 1 && image->height == 1;
    return pixelForPixel || solid ? image : nullptr;
}

//=============================================================================================================

Image SoftwareRenderer::render(const GPUFrame& frame, const GPUResources& resources)
{
    m_imageValid = false;
    return redraw(frame, resources);
}

//=============================================================================================================

const Image& SoftwareRenderer::redraw(const GPUFrame& frame, const GPUResources& resources)
{
    const int width = std::max(frame.pixel_width, 0);
    const int height = std::max(frame.pixel_height, 0);
    const GPURect whole{0, 0, width, height};
    m_redrawn.clear();
    if (!m_imageValid || !frame.damage || m_image.width != width || m_image.height != height) {
        // Without a last frame a pass that does not clear starts from transparent black
        if (m_image.width != width || m_image.height != height) {
            m_image = Image::transparent(width, height);
        } else if (!m_imageValid) {
            std::fill(m_image.rgba.begin(), m_image.rgba.end(), std::uint8_t{0});
        }
        add_damage(m_redrawn, whole);
    } else {
        for (const GPURect& rect : *frame.damage) {
            add_damage(m_redrawn, rect_intersection(rect, whole));
        }
    }
    m_imageValid = true;
    if (m_redrawn.empty()) {
        return m_image;
    }
    prepare_textures(frame, resources, m_redrawn);
    for (const GPURect& region : m_redrawn) {
        draw_region(frame, resources, region);
    }
    // The float colour of a whole large target is not kept between frames, only that of typical damage
    constexpr std::size_t kKeptPixels = std::size_t{1} << 21;
    std::size_t kept = 0;
    for (Scratch& scratch : m_scratch) {
        kept += scratch.color.capacity();
    }
    if (kept > kKeptPixels) {
        m_scratch.clear();
    }
    return m_image;
}

//=============================================================================================================

void SoftwareRenderer::prepare_textures(const GPUFrame& frame, const GPUResources& resources, const std::vector<GPURect>& regions)
{
    // Every texture the draws read is in the cache before they run, so they only read it, possibly on several
    // threads; figure textures that changed are rasterized in parallel, e.g. all layers of a first frame
    struct Job
    {
        GpuHandle handle = 0;
        const GPUTexture* texture = nullptr;
        Image image;
    };
    std::vector<Job> jobs;
    for (const GPUPass& pass : frame.passes) {
        for (const GPUDraw& draw : pass.draws) {
            const GPURect area = draw.scissor.value_or(draw.viewport.value_or(GPURect{0, 0, frame.pixel_width, frame.pixel_height}));
            const bool visible = std::ranges::any_of(regions, [&area](const GPURect& region) {
                const GPURect overlap = rect_intersection(region, area);
                return overlap.width > 0 && overlap.height > 0;
            });
            if (!visible) {
                continue;
            }
            for (const GPUTextureBinding& binding : draw.textures) {
                const GPUTexture* texture = resources.texture(binding.texture);
                if (!texture) {
                    continue;
                }
                const auto cached = m_textures.find(binding.texture);
                const bool stale = cached == m_textures.end() || cached->second.revision != texture->revision || cached->second.image.width != texture->pixel_width();
                if (!stale) {
                    continue;
                }
                if (!std::holds_alternative<DisplayList>(texture->content)) {
                    texture_image(binding.texture, *texture);
                    continue;
                }
                const bool queued = std::ranges::any_of(jobs, [&binding](const Job& job) {
                    return job.handle == binding.texture;
                });
                if (!queued) {
                    jobs.push_back(Job{binding.texture, texture, {}});
                }
            }
        }
    }
    const FontSource* fonts = m_fonts.get();
    run_parallel(jobs.size(), [&jobs, fonts](std::size_t i) {
        jobs[i].image = to_rgba_image(std::get<DisplayList>(jobs[i].texture->content), jobs[i].texture->scale, fonts);
    });
    for (Job& job : jobs) {
        CachedTexture& cached = m_textures[job.handle];
        cached.image = std::move(job.image);
        cached.revision = job.texture->revision;
    }
}

//=============================================================================================================

void SoftwareRenderer::draw_region(const GPUFrame& frame, const GPUResources& resources, const GPURect& region)
{
    // Large regions are drawn in horizontal bands on several threads; every band runs all draws clipped to it
    constexpr std::int64_t kPixelsPerBand = std::int64_t{1} << 17;
    constexpr int kMinBandRows = 16;
    const std::int64_t pixels = static_cast<std::int64_t>(region.width) * static_cast<std::int64_t>(region.height);
    const auto byArea = static_cast<std::size_t>(std::max<std::int64_t>(1, pixels / kPixelsPerBand));
    const auto byRows = static_cast<std::size_t>(std::max(1, region.height / kMinBandRows));
    const std::size_t bands = std::min({byArea, byRows, thread_count()});
    if (m_scratch.size() < bands) {
        m_scratch.resize(bands);
    }
    run_parallel(bands, [&](std::size_t band) {
        const int top = region.y + static_cast<int>(static_cast<std::int64_t>(region.height) * static_cast<std::int64_t>(band) / static_cast<std::int64_t>(bands));
        const int bottom = region.y + static_cast<int>(static_cast<std::int64_t>(region.height) * static_cast<std::int64_t>(band + 1) / static_cast<std::int64_t>(bands));
        draw_band(frame, resources, GPURect{region.x, top, region.width, bottom - top}, m_scratch[band]);
    });
}

//=============================================================================================================

void SoftwareRenderer::draw_band(const GPUFrame& frame, const GPUResources& resources, const GPURect& region, Scratch& scratch) const
{
    Target target;
    target.width = m_image.width;
    target.height = m_image.height;
    target.region = region;
    target.color = &scratch.color;
    target.depth = &scratch.depth;
    const std::size_t pixels = static_cast<std::size_t>(region.width) * static_cast<std::size_t>(region.height);
    scratch.color.resize(pixels);
    scratch.depth.clear();
    // Every band writes its own rows of the image
    std::uint8_t* image = const_cast<std::uint8_t*>(m_image.rgba.data()); // NOLINT(cppcoreguidelines-pro-type-const-cast): the bands write disjoint rows of the renderer's own image

    // The region starts as the last frame left it, as a pass that does not clear keeps the target
    const bool firstClears = !frame.passes.empty() && frame.passes.front().clear_color.has_value();
    for (int y = region.y; y < region.y + region.height && !firstClears; ++y) {
        const std::uint8_t* src = image + (static_cast<std::size_t>(y) * static_cast<std::size_t>(m_image.width) + static_cast<std::size_t>(region.x)) * 4;
        Eigen::Vector4f* dst = scratch.color.data() + target.index(region.x, y);
        for (int x = 0; x < region.width; ++x, src += 4, ++dst) {
            *dst = Eigen::Vector4f(src[0], src[1], src[2], src[3]) / 255.f;
        }
    }

    for (const GPUPass& pass : frame.passes) {
        if (pass.clear_color) {
            const Color c = *pass.clear_color;
            std::fill(scratch.color.begin(), scratch.color.end(), Eigen::Vector4f(c.r, c.g, c.b, c.a) / 255.f);
        }
        if (pass.clear_depth) {
            // Made at the far plane by the first draw that uses it
            std::fill(scratch.depth.begin(), scratch.depth.end(), 1.f);
        }
        for (const GPUDraw& d : pass.draws) {
            draw(target, d, resources);
        }
    }

    for (int y = region.y; y < region.y + region.height; ++y) {
        std::uint8_t* out = image + (static_cast<std::size_t>(y) * static_cast<std::size_t>(m_image.width) + static_cast<std::size_t>(region.x)) * 4;
        const Eigen::Vector4f* c = scratch.color.data() + target.index(region.x, y);
        for (int x = 0; x < region.width; ++x, ++c) {
            *out++ = to_byte(c->x());
            *out++ = to_byte(c->y());
            *out++ = to_byte(c->z());
            *out++ = to_byte(c->w());
        }
    }
}

//=============================================================================================================

std::size_t SoftwareRenderer::thread_count() const
{
    if (m_threads > 0) {
        return static_cast<std::size_t>(m_threads);
    }
    return std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 8);
}

//=============================================================================================================

void SoftwareRenderer::run_parallel(std::size_t count, const std::function<void(std::size_t)>& work) const
{
    if (count <= 1 || thread_count() <= 1) {
        for (std::size_t i = 0; i < count; ++i) {
            work(i);
        }
        return;
    }
    mne::ThreadPool::global().parallel_for(0, count, [&work](std::size_t i) {
        work(i);
    });
}

//=============================================================================================================

void SoftwareRenderer::draw(Target& target, const GPUDraw& draw, const GPUResources& resources) const
{
    const GPUPipeline* pipeline = resources.pipeline(draw.pipeline);
    if (!pipeline || draw.count == 0) {
        return;
    }
    const auto shaderIt = m_shaders.find(pipeline->shader);
    if (shaderIt == m_shaders.end() || !shaderIt->second.vertex || !shaderIt->second.fragment) {
        return;
    }
    const SoftwareShader& shader = shaderIt->second;
    const int varyingCount = std::clamp(shader.varying_count, 0, SoftwareBindings::kMaxVaryings);

    // Viewport and the pixels that may be written
    const GPURect viewport = draw.viewport.value_or(GPURect{0, 0, target.width, target.height});
    const GPURect& region = target.region;
    PixelRect clipRect{std::max(viewport.x, region.x), std::max(viewport.y, region.y), std::min(viewport.x + viewport.width, region.x + region.width),
                       std::min(viewport.y + viewport.height, region.y + region.height)};
    if (draw.scissor) {
        clipRect.x0 = std::max(clipRect.x0, draw.scissor->x);
        clipRect.y0 = std::max(clipRect.y0, draw.scissor->y);
        clipRect.x1 = std::min(clipRect.x1, draw.scissor->x + draw.scissor->width);
        clipRect.y1 = std::min(clipRect.y1, draw.scissor->y + draw.scissor->height);
    }
    if (clipRect.x0 >= clipRect.x1 || clipRect.y0 >= clipRect.y1) {
        return;
    }

    SoftwareBindings bindings;
    bindings.m_draw = &draw;
    for (const GPUTextureBinding& binding : draw.textures) {
        if (const GPUTexture* texture = resources.texture(binding.texture)) {
            bindings.m_textures.push_back({binding.binding, cached_image(binding.texture), texture->linear_filter});
        }
    }

    // A texture over its viewport pixel for pixel, e.g. a composed layer, or a single texel filling it: copied
    // without the shader
    if (const Image* image = overlay_image(draw, *pipeline, resources, viewport)) {
        if (image->width == 1 && image->height == 1 && (viewport.width != 1 || viewport.height != 1)) {
            fill(*target.color, region.x, region.y, region.width, *image, clipRect, pipeline->blend == GPUBlend::Alpha);
        } else {
            blit(*target.color, region.x, region.y, region.width, *image, viewport, clipRect, pipeline->blend == GPUBlend::Alpha);
        }
        return;
    }

    std::vector<const GPUBuffer*> vertexBuffers;
    vertexBuffers.reserve(draw.vertex_buffers.size());
    for (const GpuHandle handle : draw.vertex_buffers) {
        vertexBuffers.push_back(resources.buffer(handle));
    }
    const GPUBuffer* indices = draw.index_buffer != 0 ? resources.buffer(draw.index_buffer) : nullptr;
    if (draw.index_buffer != 0 && !indices) {
        return;
    }

    const auto toScreen = [&viewport](const ShadedVertex& v) {
        ScreenVertex s;
        s.inv_w = 1.f / v.clip.w();
        s.x = static_cast<float>(viewport.x) + (v.clip.x() * s.inv_w + 1.f) * 0.5f * static_cast<float>(viewport.width);
        s.y = static_cast<float>(viewport.y) + (1.f - v.clip.y() * s.inv_w) * 0.5f * static_cast<float>(viewport.height);
        s.z = v.clip.z() * s.inv_w * 0.5f + 0.5f;
        s.varyings = &v.varyings;
        return s;
    };

    // Depth test, fragment shader and blending of one fragment
    if ((pipeline->depth_test || pipeline->depth_write) && target.depth->empty()) {
        target.depth->assign(target.color->size(), 1.f);
    }
    const auto shade = [&](int x, int y, float depth, const SoftwareVaryings& varyings, bool frontFacing) {
        const std::size_t pixel = target.index(x, y);
        if (pipeline->depth_test) {
            const float stored = (*target.depth)[pixel];
            const bool pass = pipeline->depth_compare == GPUDepthCompare::Always || (pipeline->depth_compare == GPUDepthCompare::Less && depth < stored) || (pipeline->depth_compare == GPUDepthCompare::LessOrEqual && depth <= stored);
            if (!pass) {
                return;
            }
        }
        SoftwareFragment fragment;
        fragment.position = Eigen::Vector2f(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
        fragment.depth = depth;
        fragment.front_facing = frontFacing;
        const std::optional<Eigen::Vector4f> color = shader.fragment(varyings, fragment, bindings);
        if (!color) {
            return;
        }
        if (pipeline->depth_write) {
            (*target.depth)[pixel] = depth;
        }
        if (!pipeline->color_write) {
            return;
        }
        Eigen::Vector4f& dst = (*target.color)[pixel];
        // As on the GPU, an 8-bit target clamps the fragment's colour before it is blended
        const Eigen::Vector4f src = color->cwiseMax(0.f).cwiseMin(1.f);
        const float a = src.w();
        switch (pipeline->blend) {
            case GPUBlend::None:
                dst = src;
                break;
            case GPUBlend::Alpha:
                dst.head<3>() = src.head<3>() * a + dst.head<3>() * (1.f - a);
                dst.w() = a + dst.w() * (1.f - a);
                break;
            case GPUBlend::Additive:
                dst.head<3>() += src.head<3>() * a;
                dst.w() += a;
                break;
        }
        dst = dst.cwiseMax(0.f).cwiseMin(1.f);
    };

    const auto drawTriangle = [&](const ShadedVertex& a, const ShadedVertex& b, const ShadedVertex& c) {
        const std::vector<ShadedVertex> polygon = clip_polygon({a, b, c}, varyingCount);
        for (std::size_t k = 1; k + 1 < polygon.size(); ++k) {
            ScreenVertex v0 = toScreen(polygon[0]);
            ScreenVertex v1 = toScreen(polygon[k]);
            ScreenVertex v2 = toScreen(polygon[k + 1]);
            float area = edge(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
            if (area == 0.f || !std::isfinite(area)) {
                continue;
            }
            // Counter-clockwise in clip space (y up) is clockwise on the target (y down), i.e. a negative area
            const bool frontFacing = pipeline->front_counter_clockwise ? area < 0.f : area > 0.f;
            if ((pipeline->cull == GPUCull::Back && !frontFacing) || (pipeline->cull == GPUCull::Front && frontFacing)) {
                continue;
            }
            if (area < 0.f) {
                std::swap(v1, v2);
                area = -area;
            }
            const int x0 = std::max(clipRect.x0, static_cast<int>(std::floor(std::min({v0.x, v1.x, v2.x}))));
            const int x1 = std::min(clipRect.x1, static_cast<int>(std::ceil(std::max({v0.x, v1.x, v2.x}))) + 1);
            const int y0 = std::max(clipRect.y0, static_cast<int>(std::floor(std::min({v0.y, v1.y, v2.y}))));
            const int y1 = std::min(clipRect.y1, static_cast<int>(std::ceil(std::max({v0.y, v1.y, v2.y}))) + 1);
            const bool topLeft0 = top_left(v1, v2);
            const bool topLeft1 = top_left(v2, v0);
            const bool topLeft2 = top_left(v0, v1);
            SoftwareVaryings varyings{};
            for (int y = y0; y < y1; ++y) {
                const float py = static_cast<float>(y) + 0.5f;
                // The columns where every edge function can be non-negative, with a pixel of margin; the exact
                // test below decides
                int xs = x0;
                int xe = x1;
                bool empty = false;
                for (const auto& [from, to] : {std::pair{&v1, &v2}, std::pair{&v2, &v0}, std::pair{&v0, &v1}}) {
                    // edge(from, to, px, py) = offset - slope * px
                    const float slope = to->y - from->y;
                    const float offset = (to->x - from->x) * (py - from->y) + slope * from->x;
                    const auto limit = [&]() {
                        return std::clamp(offset / slope - 0.5f, static_cast<float>(x0) - 2.f, static_cast<float>(x1) + 2.f);
                    };
                    if (slope > 0.f) {
                        xe = std::min(xe, static_cast<int>(std::floor(limit())) + 2);
                    } else if (slope < 0.f) {
                        xs = std::max(xs, static_cast<int>(std::ceil(limit())) - 2);
                    } else if (offset < 0.f) {
                        empty = true;
                    }
                }
                if (empty) {
                    continue;
                }
                for (int x = xs; x < xe; ++x) {
                    const float px = static_cast<float>(x) + 0.5f;
                    const float w0 = edge(v1.x, v1.y, v2.x, v2.y, px, py);
                    const float w1 = edge(v2.x, v2.y, v0.x, v0.y, px, py);
                    const float w2 = edge(v0.x, v0.y, v1.x, v1.y, px, py);
                    if (w0 < 0.f || w1 < 0.f || w2 < 0.f || (w0 == 0.f && !topLeft0) || (w1 == 0.f && !topLeft1) || (w2 == 0.f && !topLeft2)) {
                        continue;
                    }
                    const float l0 = w0 / area;
                    const float l1 = w1 / area;
                    const float l2 = w2 / area;
                    const float depth = l0 * v0.z + l1 * v1.z + l2 * v2.z;
                    // Perspective-correct varyings
                    const float p0 = l0 * v0.inv_w;
                    const float p1 = l1 * v1.inv_w;
                    const float p2 = l2 * v2.inv_w;
                    const float norm = 1.f / (p0 + p1 + p2);
                    for (std::size_t i = 0; i < static_cast<std::size_t>(varyingCount); ++i) {
                        varyings[i] = ((*v0.varyings)[i] * p0 + (*v1.varyings)[i] * p1 + (*v2.varyings)[i] * p2) * norm;
                    }
                    shade(x, y, depth, varyings, frontFacing);
                }
            }
        }
    };

    const auto drawLine = [&](ShadedVertex a, ShadedVertex b) {
        // Clip against the near and far planes
        for (const bool nearPlane : {true, false}) {
            const float da = plane_distance(a.clip, nearPlane);
            const float db = plane_distance(b.clip, nearPlane);
            if (da < 0.f && db < 0.f) {
                return;
            }
            if (da < 0.f) {
                a = mix(a, b, da / (da - db), varyingCount);
            } else if (db < 0.f) {
                b = mix(a, b, da / (da - db), varyingCount);
            }
        }
        const ScreenVertex s0 = toScreen(a);
        const ScreenVertex s1 = toScreen(b);
        const float dx = s1.x - s0.x;
        const float dy = s1.y - s0.y;
        // One fragment per pixel along the major axis; the last pixel is left to the next segment
        const int steps = static_cast<int>(std::lround(std::max(std::abs(dx), std::abs(dy))));
        SoftwareVaryings varyings{};
        for (int step = 0; step < std::max(steps, 1); ++step) {
            const float t = steps > 0 ? (static_cast<float>(step) + 0.5f) / static_cast<float>(steps) : 0.f;
            const int x = static_cast<int>(std::floor(s0.x + t * dx));
            const int y = static_cast<int>(std::floor(s0.y + t * dy));
            if (x < clipRect.x0 || x >= clipRect.x1 || y < clipRect.y0 || y >= clipRect.y1) {
                continue;
            }
            for (std::size_t i = 0; i < static_cast<std::size_t>(varyingCount); ++i) {
                varyings[i] = (*s0.varyings)[i] + t * ((*s1.varyings)[i] - (*s0.varyings)[i]);
            }
            shade(x, y, s0.z + t * (s1.z - s0.z), varyings, true);
        }
    };

    const auto drawPoint = [&](const ShadedVertex& v) {
        if (plane_distance(v.clip, true) < 0.f || plane_distance(v.clip, false) < 0.f) {
            return;
        }
        const ScreenVertex s = toScreen(v);
        const int x = static_cast<int>(std::floor(s.x));
        const int y = static_cast<int>(std::floor(s.y));
        if (x >= clipRect.x0 && x < clipRect.x1 && y >= clipRect.y0 && y < clipRect.y1) {
            shade(x, y, s.z, *s.varyings, true);
        }
    };

    for (std::uint32_t instance = 0; instance < draw.instance_count; ++instance) {
        // Run the vertex shader once per referenced vertex
        std::vector<ShadedVertex> shaded(draw.count);
        for (std::uint32_t k = 0; k < draw.count; ++k) {
            const std::uint32_t vertex = index_at(indices, draw.first + k);
            SoftwareAttributes attributes;
            attributes.fill(Eigen::Vector4f(0.f, 0.f, 0.f, 1.f));
            for (const GPUVertexAttribute& attribute : pipeline->attributes) {
                if (attribute.location < 0 || attribute.location >= SoftwareBindings::kMaxAttributes || attribute.binding < 0 || attribute.binding >= std::ssize(vertexBuffers) || attribute.binding >= std::ssize(pipeline->bindings)) {
                    continue;
                }
                const GPUBuffer* buffer = vertexBuffers[static_cast<std::size_t>(attribute.binding)];
                if (!buffer) {
                    continue;
                }
                const GPUVertexBinding& layout = pipeline->bindings[static_cast<std::size_t>(attribute.binding)];
                const std::size_t element = layout.per_instance ? instance : vertex;
                attributes[static_cast<std::size_t>(attribute.location)] = fetch(*buffer, element * layout.stride + attribute.offset, attribute.format);
            }
            ShadedVertex& out = shaded[k];
            out.clip = shader.vertex(attributes, bindings, out.varyings);
        }

        switch (pipeline->topology) {
            case GPUTopology::Triangles:
                for (std::size_t k = 0; k + 2 < shaded.size(); k += 3) {
                    drawTriangle(shaded[k], shaded[k + 1], shaded[k + 2]);
                }
                break;
            case GPUTopology::TriangleStrip:
                for (std::size_t k = 0; k + 2 < shaded.size(); ++k) {
                    // Every other triangle is reversed to keep the strip's winding
                    if (k % 2 == 0) {
                        drawTriangle(shaded[k], shaded[k + 1], shaded[k + 2]);
                    } else {
                        drawTriangle(shaded[k + 1], shaded[k], shaded[k + 2]);
                    }
                }
                break;
            case GPUTopology::Lines:
                for (std::size_t k = 0; k + 1 < shaded.size(); k += 2) {
                    drawLine(shaded[k], shaded[k + 1]);
                }
                break;
            case GPUTopology::LineStrip:
                for (std::size_t k = 0; k + 1 < shaded.size(); ++k) {
                    drawLine(shaded[k], shaded[k + 1]);
                }
                break;
            case GPUTopology::Points:
                for (const ShadedVertex& v : shaded) {
                    drawPoint(v);
                }
                break;
        }
    }
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

Image rgba_image_of(const DisplayList& list, double scale, const FontSource* fonts);

/**
 * A large figure is rasterized in horizontal bands on the thread pool: every band draws the whole figure moved up by
 * its first row, into an image of its rows.
 */
Image banded_rgba_image(const DisplayList& list, double scale, const FontSource* fonts, int width, int height, std::size_t bands)
{
    Image image = Image::transparent(width, height);
    mne::ThreadPool::global().parallel_for(0, bands, [&](std::size_t band) {
        const int top = static_cast<int>(static_cast<std::int64_t>(height) * static_cast<std::int64_t>(band) / static_cast<std::int64_t>(bands));
        const int bottom = static_cast<int>(static_cast<std::int64_t>(height) * static_cast<std::int64_t>(band + 1) / static_cast<std::int64_t>(bands));
        DisplayList part = list;
        part.height = (bottom - top) / scale;
        const Affine2D up = Affine2D::translation(0.0, -top / scale);
        for (Command& command : part.commands) {
            command.transform = command.transform * up;
            for (Clip& clip : command.clips) {
                clip.transform = clip.transform * up;
            }
        }
        const Image rows = rgba_image_of(part, scale, fonts);
        const int count = std::min(bottom - top, rows.height);
        const int columns = std::min(width, rows.width);
        for (int y = 0; y < count; ++y) {
            std::memcpy(image.rgba.data() + (static_cast<std::size_t>(top + y) * static_cast<std::size_t>(width)) * 4,
                        rows.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rows.width) * 4, static_cast<std::size_t>(columns) * 4);
        }
    });
    return image;
}

} // namespace

Image mne::viz::to_rgba_image(const DisplayList& list, double scale, const FontSource* fonts)
{
    // The bands share the work of a large figure, e.g. a butterfly plot of hundreds of traces
    constexpr std::int64_t kPixelsPerBand = std::int64_t{1} << 17;
    const double s = scale > 0.0 ? scale : 1.0;
    const auto width = static_cast<int>(std::ceil(list.width * s));
    const auto height = static_cast<int>(std::ceil(list.height * s));
    const std::int64_t pixels = static_cast<std::int64_t>(std::max(width, 0)) * static_cast<std::int64_t>(std::max(height, 0));
    const auto bands = static_cast<std::size_t>(std::clamp<std::int64_t>(std::min<std::int64_t>(pixels / kPixelsPerBand, height / 32), 1, 8));
    if (bands > 1) {
        return banded_rgba_image(list, s, fonts, width, height, bands);
    }
    return rgba_image_of(list, s, fonts);
}

//=============================================================================================================

namespace
{

Image rgba_image_of(const DisplayList& list, double scale, const FontSource* fonts)
{
    RasterOptions options;
    options.scale = scale;
    options.fonts = fonts;
    if (list.background && list.background->a == 255) {
        // An opaque figure: one pass, every pixel opaque
        const mne::RasterImage opaque = to_raster(list, options);
        Image image = Image::transparent(opaque.width(), opaque.height());
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                const mne::RGB c = opaque.pixel(x, y);
                image.set_pixel(x, y, Color{c.r, c.g, c.b, 255});
            }
        }
        return image;
    }
    options.background = Color::black();
    const mne::RasterImage onBlack = to_raster(list, options);
    options.background = Color::white();
    const mne::RasterImage onWhite = to_raster(list, options);

    Image image = Image::transparent(onBlack.width(), onBlack.height());
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const mne::RGB black = onBlack.pixel(x, y);
            const mne::RGB white = onWhite.pixel(x, y);
            // On black a pixel is c * a, on white c * a + 255 * (1 - a)
            const int alpha = std::clamp(255 - ((white.r - black.r) + (white.g - black.g) + (white.b - black.b)) / 3, 0, 255);
            if (alpha == 0) {
                continue;
            }
            const auto unmix = [alpha](int premultiplied) {
                return static_cast<std::uint8_t>(std::clamp((premultiplied * 255 + alpha / 2) / alpha, 0, 255));
            };
            image.set_pixel(x, y, Color{unmix(black.r), unmix(black.g), unmix(black.b), static_cast<std::uint8_t>(alpha)});
        }
    }
    return image;
}

} // namespace
