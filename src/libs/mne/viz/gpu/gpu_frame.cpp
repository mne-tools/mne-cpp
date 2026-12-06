//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     gpu_frame.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    GPUResources definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "gpu_frame.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

namespace
{

/** The resource of a handle if it has type T, else nullptr; const if @p resources is. */
template<typename T, typename Resources>
auto find(Resources& resources, GpuHandle handle) -> decltype(std::get_if<T>(resources.data()))
{
    if (handle == 0 || handle > resources.size()) {
        return nullptr;
    }
    return std::get_if<T>(&resources[handle - 1]);
}

} // namespace

//=============================================================================================================

GpuHandle GPUResources::create_buffer(GPUBufferUsage usage)
{
    GPUBuffer buffer;
    buffer.usage = usage;
    buffer.revision = ++m_revision;
    m_resources.emplace_back(std::move(buffer));
    return static_cast<GpuHandle>(m_resources.size());
}

//=============================================================================================================

void GPUResources::set_buffer_data(GpuHandle buffer, std::span<const std::byte> bytes)
{
    if (GPUBuffer* target = find<GPUBuffer>(m_resources, buffer)) {
        // The same contents keep the revision, so nothing is uploaded or drawn again
        if (std::ranges::equal(target->data, bytes)) {
            return;
        }
        target->data.assign(bytes.begin(), bytes.end());
        target->revision = ++m_revision;
    }
}

//=============================================================================================================

GpuHandle GPUResources::create_texture(GPUTexture texture)
{
    texture.revision = ++m_revision;
    m_resources.emplace_back(std::move(texture));
    return static_cast<GpuHandle>(m_resources.size());
}

//=============================================================================================================

void GPUResources::set_texture(GpuHandle texture, std::variant<Image, DisplayList> content, double scale)
{
    if (GPUTexture* target = find<GPUTexture>(m_resources, texture)) {
        if (target->scale == scale && target->content == content) {
            return;
        }
        target->content = std::move(content);
        target->scale = scale;
        target->revision = ++m_revision;
    }
}

//=============================================================================================================

GpuHandle GPUResources::create_pipeline(GPUPipeline pipeline)
{
    m_resources.emplace_back(std::move(pipeline));
    return static_cast<GpuHandle>(m_resources.size());
}

//=============================================================================================================

void GPUResources::release(GpuHandle handle)
{
    if (handle != 0 && handle <= m_resources.size()) {
        m_resources[handle - 1] = std::monostate{};
    }
}

//=============================================================================================================

const GPUBuffer* GPUResources::buffer(GpuHandle handle) const
{
    return find<GPUBuffer>(m_resources, handle);
}

//=============================================================================================================

const GPUTexture* GPUResources::texture(GpuHandle handle) const
{
    return find<GPUTexture>(m_resources, handle);
}

//=============================================================================================================

const GPUPipeline* GPUResources::pipeline(GpuHandle handle) const
{
    return find<GPUPipeline>(m_resources, handle);
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

GPURect mne::viz::rect_intersection(const GPURect& a, const GPURect& b)
{
    const int x0 = std::max(a.x, b.x);
    const int y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.width, b.x + b.width);
    const int y1 = std::min(a.y + a.height, b.y + b.height);
    return GPURect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

//=============================================================================================================

GPURect mne::viz::rect_union(const GPURect& a, const GPURect& b)
{
    if (a.width <= 0 || a.height <= 0) {
        return b;
    }
    if (b.width <= 0 || b.height <= 0) {
        return a;
    }
    const int x0 = std::min(a.x, b.x);
    const int y0 = std::min(a.y, b.y);
    const int x1 = std::max(a.x + a.width, b.x + b.width);
    const int y1 = std::max(a.y + a.height, b.y + b.height);
    return GPURect{x0, y0, x1 - x0, y1 - y0};
}

//=============================================================================================================

void mne::viz::add_damage(std::vector<GPURect>& damage, const GPURect& rect, std::size_t max_rects)
{
    if (rect.width <= 0 || rect.height <= 0) {
        return;
    }
    const auto area = [](const GPURect& r) {
        return static_cast<std::int64_t>(r.width) * static_cast<std::int64_t>(r.height);
    };
    const auto touching = [](const GPURect& a, const GPURect& b) {
        return a.x <= b.x + b.width && b.x <= a.x + a.width && a.y <= b.y + b.height && b.y <= a.y + a.height;
    };
    // Merging may make the union touch others, so merge until nothing touches
    GPURect merged = rect;
    for (bool again = true; again;) {
        again = false;
        for (auto it = damage.begin(); it != damage.end(); ++it) {
            if (touching(*it, merged)) {
                merged = rect_union(*it, merged);
                damage.erase(it);
                again = true;
                break;
            }
        }
    }
    damage.push_back(merged);
    max_rects = std::max<std::size_t>(max_rects, 1);
    while (damage.size() > max_rects) {
        std::size_t bestA = 0;
        std::size_t bestB = 1;
        std::int64_t bestCost = std::numeric_limits<std::int64_t>::max();
        for (std::size_t i = 0; i < damage.size(); ++i) {
            for (std::size_t j = i + 1; j < damage.size(); ++j) {
                const std::int64_t cost = area(rect_union(damage[i], damage[j])) - area(damage[i]) - area(damage[j]);
                if (cost < bestCost) {
                    bestCost = cost;
                    bestA = i;
                    bestB = j;
                }
            }
        }
        const GPURect joined = rect_union(damage[bestA], damage[bestB]);
        damage.erase(damage.begin() + static_cast<std::ptrdiff_t>(bestB));
        damage.erase(damage.begin() + static_cast<std::ptrdiff_t>(bestA));
        add_damage(damage, joined, max_rects);
    }
}
