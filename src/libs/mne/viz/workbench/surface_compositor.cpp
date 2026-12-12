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
#include <cstring>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

// Clip-space corners and texture coordinates of a quad over the whole viewport
constexpr std::array<float, 16> kQuad = {-1.f, 1.f, 0.f, 0.f, -1.f, -1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 1.f, -1.f, 1.f, 1.f};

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

bool EmbeddedSurface::show_file_dialog(const FileDialogRequest& request, FileDialogCallback done)
{
    RenderSurface* surface = m_owner.surface();
    return surface && surface->show_file_dialog(request, std::move(done));
}

//=============================================================================================================

void EmbeddedSurface::set_clipboard_text(const std::string& text)
{
    if (RenderSurface* surface = m_owner.surface()) {
        surface->set_clipboard_text(text);
    }
}

//=============================================================================================================

std::string EmbeddedSurface::clipboard_text() const
{
    const RenderSurface* surface = m_owner.surface();
    return surface ? surface->clipboard_text() : std::string{};
}

//=============================================================================================================

void EmbeddedSurface::set_text_input(bool active, const Rect& caret)
{
    if (RenderSurface* surface = m_owner.surface()) {
        surface->set_text_input(active, Rect{caret.x + m_offset.x, caret.y + m_offset.y, caret.width, caret.height});
    }
}

//=============================================================================================================

void EmbeddedSurface::set_offset(const Point& offset)
{
    m_offset = offset;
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
    m_items.clear();
    m_extraDamage.clear();
    m_clear = clear;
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
    const GPURect visible = rect_intersection(viewport, whole);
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
        m_items.push_back(Item{"L" + std::string(key), pixels, {pixels}});
    } else {
        m_items.push_back(Item{"L" + std::string(key), pixels, {}});
    }
    quad(layer.texture, pixels);
}

//=============================================================================================================

void SurfaceCompositor::add_fill(const Rect& rect, Color color)
{
    if (color.a == 0) {
        return;
    }
    const GPURect pixels = pixel_rect(rect, m_target.device_pixel_ratio);
    const std::string id = "F" + std::to_string(packed(color)) + "#";
    const auto occurrence = std::ranges::count_if(m_items, [&id](const Item& item) {
        return item.id.starts_with(id);
    });
    m_items.push_back(Item{id + std::to_string(occurrence), pixels, {}});
    fill_quad(pixels, color);
}

//=============================================================================================================

void SurfaceCompositor::add_damage_rect(const Rect& rect)
{
    m_extraDamage.push_back(pixel_rect(rect, m_target.device_pixel_ratio));
}

//=============================================================================================================

void SurfaceCompositor::fill_quad(const GPURect& pixels, Color color)
{
    GpuHandle& texture = m_fills[packed(color)];
    if (texture == 0) {
        Image pixel = Image::transparent(1, 1);
        pixel.set_pixel(0, 0, color);
        GPUTexture fill;
        fill.content = std::move(pixel);
        fill.linear_filter = false;
        texture = m_resources.create_texture(std::move(fill));
    }
    quad(texture, pixels);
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
    add_client(client, rect, rect);
}

//=============================================================================================================

void SurfaceCompositor::add_client(RenderSurfaceClient& client, const Rect& rect, const Rect& clip)
{
    const double ratio = m_target.device_pixel_ratio;
    const GPURect area = pixel_rect(rect, ratio);
    // The pixels of the child that are shown
    const GPURect shown = rect_intersection(area, pixel_rect(clip, ratio));
    if (area.width <= 0 || area.height <= 0 || shown.width <= 0 || shown.height <= 0) {
        return;
    }
    if (auto* embedded = dynamic_cast<EmbeddedSurface*>(client.surface())) {
        embedded->set_offset(Point{rect.x, rect.y});
    }
    // The part of the child that is seen, in its units, e.g. for the lists it opens
    client.set_visible_rect(Rect{shown.x / ratio - rect.x, shown.y / ratio - rect.y, shown.width / ratio, shown.height / ratio});
    GPUFrameTarget target = m_target;
    target.pixel_width = area.width;
    target.pixel_height = area.height;
    const GPUFrame frame = client.frame(target);
    const GPUResources& source = client.resources();

    Item item{"C" + std::to_string(std::hash<const RenderSurfaceClient*>{}(&client)), shown, {}};
    if (frame.damage) {
        m_signatures.erase(&client);
        for (const GPURect& damaged : *frame.damage) {
            item.changed.push_back(rect_intersection(GPURect{damaged.x + area.x, damaged.y + area.y, damaged.width, damaged.height}, shown));
        }
    } else {
        // A child that does not know its damage changed where its frame differs from its last one
        std::vector<std::uint64_t> now = signature(frame, source, area);
        std::vector<std::uint64_t>& last = m_signatures[&client];
        if (now != last) {
            item.changed.push_back(shown);
            last = std::move(now);
        }
    }
    m_items.push_back(std::move(item));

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
            fill_quad(shown, Color{pass.clear_color->r, pass.clear_color->g, pass.clear_color->b, 255});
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
            GPURect scissor = shown;
            if (draw.scissor) {
                scissor = rect_intersection(shown, GPURect{draw.scissor->x + area.x, draw.scissor->y + area.y, draw.scissor->width, draw.scissor->height});
            }
            mapped.scissor = rect_intersection(scissor, GPURect{0, 0, m_target.pixel_width, m_target.pixel_height});
            if (mapped.scissor->width > 0 && mapped.scissor->height > 0 && mapped.pipeline != 0) {
                m_frame.passes.back().draws.push_back(std::move(mapped));
            }
        }
    }
}

//=============================================================================================================

GPUFrame SurfaceCompositor::finish()
{
    m_frame.damage = frame_damage();
    m_previousItems = std::move(m_items);
    m_items.clear();
    m_previousTarget = m_target;
    m_previousClear = m_clear;
    m_composed = true;
    return std::move(m_frame);
}

//=============================================================================================================

std::optional<std::vector<GPURect>> SurfaceCompositor::frame_damage() const
{
    if (!m_composed || !m_previousTarget || m_previousTarget->pixel_width != m_target.pixel_width || m_previousTarget->pixel_height != m_target.pixel_height ||
        m_previousTarget->device_pixel_ratio != m_target.device_pixel_ratio || m_previousTarget->clip_correction != m_target.clip_correction ||
        m_previousClear != m_clear) {
        return std::nullopt;
    }
    std::vector<GPURect> damage;
    std::map<std::string_view, std::size_t> previous;
    for (std::size_t i = 0; i < m_previousItems.size(); ++i) {
        previous.emplace(m_previousItems[i].id, i);
    }
    std::vector<bool> kept(m_previousItems.size(), false);
    std::size_t lastIndex = 0;
    bool any = false;
    for (const Item& item : m_items) {
        const auto found = previous.find(item.id);
        if (found == previous.end()) {
            add_damage(damage, item.rect);
            continue;
        }
        const Item& before = m_previousItems[found->second];
        kept[found->second] = true;
        // An item drawn before one that preceded it changes how the two overlap
        const bool reordered = any && found->second < lastIndex;
        lastIndex = std::max(lastIndex, found->second);
        any = true;
        if (before.rect != item.rect || reordered) {
            add_damage(damage, before.rect);
            add_damage(damage, item.rect);
            continue;
        }
        for (const GPURect& rect : item.changed) {
            add_damage(damage, rect);
        }
    }
    for (std::size_t i = 0; i < m_previousItems.size(); ++i) {
        if (!kept[i]) {
            add_damage(damage, m_previousItems[i].rect);
        }
    }
    for (const GPURect& rect : m_extraDamage) {
        add_damage(damage, rect);
    }
    const GPURect whole{0, 0, m_target.pixel_width, m_target.pixel_height};
    for (GPURect& rect : damage) {
        rect = rect_intersection(rect, whole);
    }
    std::erase_if(damage, [](const GPURect& rect) {
        return rect.width <= 0 || rect.height <= 0;
    });
    return damage;
}

//=============================================================================================================

std::vector<std::uint64_t> SurfaceCompositor::signature(const GPUFrame& frame, const GPUResources& source, const GPURect& area) const
{
    std::vector<std::uint64_t> out;
    const auto rect = [&out](const std::optional<GPURect>& r) {
        out.push_back(r ? 1u : 0u);
        if (r) {
            out.push_back((static_cast<std::uint64_t>(static_cast<std::uint32_t>(r->x)) << 32) | static_cast<std::uint32_t>(r->y));
            out.push_back((static_cast<std::uint64_t>(static_cast<std::uint32_t>(r->width)) << 32) | static_cast<std::uint32_t>(r->height));
        }
    };
    const auto revision = [&out, &source](GpuHandle handle) {
        out.push_back(handle);
        if (const GPUBuffer* buffer = source.buffer(handle)) {
            out.push_back(buffer->revision);
        } else if (const GPUTexture* texture = source.texture(handle)) {
            out.push_back(texture->revision);
        }
    };
    rect(area);
    for (const GPUPass& pass : frame.passes) {
        out.push_back(pass.clear_color ? (std::uint64_t{1} << 32) | packed(*pass.clear_color) : 0u);
        out.push_back(pass.clear_depth ? 1u : 0u);
        for (const GPUDraw& draw : pass.draws) {
            out.push_back(draw.pipeline);
            for (const GpuHandle buffer : draw.vertex_buffers) {
                revision(buffer);
            }
            revision(draw.index_buffer);
            out.push_back((static_cast<std::uint64_t>(draw.first) << 32) | draw.count);
            out.push_back(draw.instance_count);
            for (const GPUUniformBlock& block : draw.uniforms) {
                out.push_back((static_cast<std::uint64_t>(static_cast<std::uint32_t>(block.binding)) << 32) | block.data.size());
                for (std::size_t i = 0; i < block.data.size(); i += sizeof(std::uint64_t)) {
                    std::uint64_t word = 0;
                    std::memcpy(&word, block.data.data() + i, std::min(sizeof(word), block.data.size() - i));
                    out.push_back(word);
                }
            }
            for (const GPUTextureBinding& binding : draw.textures) {
                out.push_back(static_cast<std::uint64_t>(binding.binding));
                revision(binding.texture);
            }
            rect(draw.viewport);
            rect(draw.scissor);
        }
    }
    return out;
}

//=============================================================================================================

void SurfaceCompositor::forget(const RenderSurfaceClient& client)
{
    m_signatures.erase(&client);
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

//=============================================================================================================

CursorShape EmbeddedSurface::cursor() const
{
    return m_cursor;
}

//=============================================================================================================

const GPUResources& SurfaceCompositor::resources() const
{
    return m_resources;
}

//=============================================================================================================

std::uint64_t SurfaceCompositor::layer_draws() const
{
    return m_layerDraws;
}
