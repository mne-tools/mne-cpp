//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     surface_compositor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the SurfaceCompositor and the EmbeddedSurface.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "surface_compositor.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

// Clip-space corners and texture coordinates of a quad over the whole viewport
constexpr std::array<float, 16> kQuad = {-1.f, 1.f, 0.f, 0.f, -1.f, -1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 1.f, -1.f, 1.f, 1.f};

GPURect intersected(const GPURect& a, const GPURect& b)
{
    const int x0 = std::max(a.x, b.x);
    const int y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.width, b.x + b.width);
    const int y1 = std::min(a.y + a.height, b.y + b.height);
    return GPURect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

std::uint32_t packed(Color c)
{
    return (static_cast<std::uint32_t>(c.r) << 24) | (static_cast<std::uint32_t>(c.g) << 16) | (static_cast<std::uint32_t>(c.b) << 8) | c.a;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

EmbeddedSurface::EmbeddedSurface(const RenderSurfaceClient& owner)
: m_owner(owner)
{
}

//=============================================================================================================

void EmbeddedSurface::request_update()
{
    m_update = true;
    if (RenderSurface* surface = m_owner.surface()) {
        surface->request_update();
    }
}

//=============================================================================================================

void EmbeddedSurface::set_cursor(CursorShape shape)
{
    m_cursor = shape;
    if (RenderSurface* surface = m_owner.surface()) {
        surface->set_cursor(shape);
    }
}

//=============================================================================================================

std::int64_t EmbeddedSurface::now_ms() const
{
    const RenderSurface* surface = m_owner.surface();
    return surface ? surface->now_ms() : 0;
}

//=============================================================================================================

bool EmbeddedSurface::take_update()
{
    return std::exchange(m_update, false);
}

//=============================================================================================================

SurfaceCompositor::SurfaceCompositor()
{
    GPUPipeline overlay;
    overlay.shader = "screen_overlay";
    overlay.bindings = {{4 * sizeof(float), false}};
    overlay.attributes = {{0, 0, GPUVertexFormat::Float2, 0}, {1, 0, GPUVertexFormat::Float2, 2 * sizeof(float)}};
    overlay.topology = GPUTopology::TriangleStrip;
    overlay.blend = GPUBlend::Alpha;
    m_pipeline = m_resources.create_pipeline(std::move(overlay));
    m_quad = m_resources.create_buffer(GPUBufferUsage::Vertex);
    m_resources.set_buffer_values(m_quad, std::span<const float>(kQuad));
}

//=============================================================================================================

GPURect SurfaceCompositor::pixel_rect(const Rect& rect, double ratio)
{
    const auto x0 = static_cast<int>(std::lround(rect.x * ratio));
    const auto y0 = static_cast<int>(std::lround(rect.y * ratio));
    const auto x1 = static_cast<int>(std::lround(rect.right() * ratio));
    const auto y1 = static_cast<int>(std::lround(rect.bottom() * ratio));
    return GPURect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

//=============================================================================================================

void SurfaceCompositor::begin(const GPUFrameTarget& target, std::optional<Color> clear)
{
    m_target = target;
    if (m_target.device_pixel_ratio <= 0.0) {
        m_target.device_pixel_ratio = 1.0;
    }
    m_frame = GPUFrame{};
    m_frame.pixel_width = target.pixel_width;
    m_frame.pixel_height = target.pixel_height;
    m_frame.device_pixel_ratio = m_target.device_pixel_ratio;
    GPUPass pass;
    pass.clear_color = clear;
    pass.clear_depth = true;
    m_frame.passes.push_back(std::move(pass));
}

//=============================================================================================================

void SurfaceCompositor::quad(GpuHandle texture, const GPURect& viewport)
{
    const GPURect whole{0, 0, m_target.pixel_width, m_target.pixel_height};
    const GPURect visible = intersected(viewport, whole);
    if (visible.width <= 0 || visible.height <= 0) {
        return;
    }
    GPUDraw draw;
    draw.pipeline = m_pipeline;
    draw.vertex_buffers = {m_quad};
    draw.count = 4;
    draw.textures = {{0, texture}};
    draw.viewport = viewport;
    draw.scissor = visible;
    m_frame.passes.back().draws.push_back(std::move(draw));
}

//=============================================================================================================

void SurfaceCompositor::add_layer(std::string_view key, const Rect& rect, std::uint64_t revision, const std::function<DisplayList()>& draw)
{
    const double ratio = m_target.device_pixel_ratio;
    const GPURect pixels = pixel_rect(rect, ratio);
    if (pixels.width <= 0 || pixels.height <= 0) {
        return;
    }
    auto it = m_layers.find(key);
    if (it == m_layers.end()) {
        it = m_layers.emplace(std::string(key), Layer{}).first;
    }
    Layer& layer = it->second;
    if (layer.texture == 0 || layer.revision != revision || layer.pixel_width != pixels.width || layer.pixel_height != pixels.height) {
        DisplayList list = draw();
        // The texture has exactly the pixels of the viewport, so it is sampled one to one
        const double scale = list.width > 0.0 ? pixels.width / list.width : ratio;
        if (layer.texture == 0) {
            GPUTexture texture;
            texture.content = std::move(list);
            texture.scale = scale;
            texture.linear_filter = false;
            layer.texture = m_resources.create_texture(std::move(texture));
        } else {
            m_resources.set_texture(layer.texture, std::move(list), scale);
        }
        layer.revision = revision;
        layer.pixel_width = pixels.width;
        layer.pixel_height = pixels.height;
        ++m_layerDraws;
    }
    quad(layer.texture, pixels);
}

//=============================================================================================================

void SurfaceCompositor::add_fill(const Rect& rect, Color color)
{
    if (color.a == 0) {
        return;
    }
    GpuHandle& texture = m_fills[packed(color)];
    if (texture == 0) {
        Image pixel = Image::transparent(1, 1);
        pixel.set_pixel(0, 0, color);
        GPUTexture fill;
        fill.content = std::move(pixel);
        fill.linear_filter = false;
        texture = m_resources.create_texture(std::move(fill));
    }
    quad(texture, pixel_rect(rect, m_target.device_pixel_ratio));
}

//=============================================================================================================

GpuHandle SurfaceCompositor::copy_of(const RenderSurfaceClient& client, const GPUResources& source, GpuHandle handle)
{
    if (handle == 0) {
        return 0;
    }
    Copy& copy = m_copies[{&client, handle}];
    if (const GPUBuffer* buffer = source.buffer(handle)) {
        if (copy.handle == 0) {
            copy.handle = m_resources.create_buffer(buffer->usage);
            copy.revision = 0;
        }
        if (copy.revision != buffer->revision) {
            m_resources.set_buffer_data(copy.handle, buffer->data);
            copy.revision = buffer->revision;
        }
    } else if (const GPUTexture* texture = source.texture(handle)) {
        if (copy.handle == 0) {
            copy.handle = m_resources.create_texture(*texture);
            copy.revision = texture->revision;
        } else if (copy.revision != texture->revision) {
            m_resources.set_texture(copy.handle, texture->content, texture->scale);
            copy.revision = texture->revision;
        }
    } else if (const GPUPipeline* pipeline = source.pipeline(handle)) {
        if (copy.handle == 0) {
            copy.handle = m_resources.create_pipeline(*pipeline);
        }
    }
    return copy.handle;
}

//=============================================================================================================

void SurfaceCompositor::add_client(RenderSurfaceClient& client, const Rect& rect)
{
    const double ratio = m_target.device_pixel_ratio;
    const GPURect area = pixel_rect(rect, ratio);
    if (area.width <= 0 || area.height <= 0) {
        return;
    }
    GPUFrameTarget target = m_target;
    target.pixel_width = area.width;
    target.pixel_height = area.height;
    const GPUFrame frame = client.frame(target);
    const GPUResources& source = client.resources();

    for (const GPUPass& pass : frame.passes) {
        // Only passes of 3-D children clear the depth buffer; 2-D children share one pass
        const bool depth = std::ranges::any_of(pass.draws, [&source](const GPUDraw& draw) {
            const GPUPipeline* pipeline = source.pipeline(draw.pipeline);
            return pipeline && (pipeline->depth_test || pipeline->depth_write);
        });
        if (pass.clear_depth && depth) {
            GPUPass next;
            next.clear_color = std::nullopt;
            next.clear_depth = true;
            m_frame.passes.push_back(std::move(next));
        }
        if (pass.clear_color) {
            add_fill(rect, Color{pass.clear_color->r, pass.clear_color->g, pass.clear_color->b, 255});
        }
        for (const GPUDraw& draw : pass.draws) {
            GPUDraw mapped = draw;
            mapped.pipeline = copy_of(client, source, draw.pipeline);
            for (GpuHandle& buffer : mapped.vertex_buffers) {
                buffer = copy_of(client, source, buffer);
            }
            mapped.index_buffer = copy_of(client, source, draw.index_buffer);
            for (GPUTextureBinding& binding : mapped.textures) {
                binding.texture = copy_of(client, source, binding.texture);
            }
            const GPURect viewport = draw.viewport.value_or(GPURect{0, 0, area.width, area.height});
            mapped.viewport = GPURect{viewport.x + area.x, viewport.y + area.y, viewport.width, viewport.height};
            GPURect scissor = area;
            if (draw.scissor) {
                scissor = intersected(area, GPURect{draw.scissor->x + area.x, draw.scissor->y + area.y, draw.scissor->width, draw.scissor->height});
            }
            mapped.scissor = intersected(scissor, GPURect{0, 0, m_target.pixel_width, m_target.pixel_height});
            if (mapped.scissor->width > 0 && mapped.scissor->height > 0 && mapped.pipeline != 0) {
                m_frame.passes.back().draws.push_back(std::move(mapped));
            }
        }
    }
}

//=============================================================================================================

GPUFrame SurfaceCompositor::finish()
{
    return std::move(m_frame);
}

//=============================================================================================================

void SurfaceCompositor::forget(const RenderSurfaceClient& client)
{
    for (auto it = m_copies.begin(); it != m_copies.end();) {
        if (it->first.first == &client) {
            m_resources.release(it->second.handle);
            it = m_copies.erase(it);
        } else {
            ++it;
        }
    }
}

//=============================================================================================================

void SurfaceCompositor::forget_layer(std::string_view key)
{
    if (const auto it = m_layers.find(key); it != m_layers.end()) {
        m_resources.release(it->second.texture);
        m_layers.erase(it);
    }
}
