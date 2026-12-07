//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_gpu_renderer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of SDLGPURenderer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_gpu_renderer.h"
#include "sdl_gpu_shaders.h"
#include <mne/base/thread_pool.h>
#include <mne/viz/figures/font_source.h>
#include <mne/viz/gpu/software_renderer.h>

#include <SDL3/SDL.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl;

//=============================================================================================================
// DEFINE STATIC HELPERS
//=============================================================================================================

namespace
{

using mne::viz::sdl::detail::find_shader;
using mne::viz::sdl::detail::SDLShaderPair;
using mne::viz::sdl::detail::SDLShaderStage;

constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

SDL_GPUVertexElementFormat to_sdl(GPUVertexFormat format)
{
    switch (format) {
        case GPUVertexFormat::Float:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
        case GPUVertexFormat::Float2:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
        case GPUVertexFormat::Float3:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
        case GPUVertexFormat::Float4:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
        case GPUVertexFormat::UNormByte4:
            return SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
    }
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
}

SDL_GPUPrimitiveType to_sdl(GPUTopology topology)
{
    switch (topology) {
        case GPUTopology::Triangles:
            return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        case GPUTopology::TriangleStrip:
            return SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
        case GPUTopology::Lines:
            return SDL_GPU_PRIMITIVETYPE_LINELIST;
        case GPUTopology::LineStrip:
            return SDL_GPU_PRIMITIVETYPE_LINESTRIP;
        case GPUTopology::Points:
            return SDL_GPU_PRIMITIVETYPE_POINTLIST;
    }
    return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
}

SDL_GPUCompareOp to_sdl(GPUDepthCompare compare)
{
    switch (compare) {
        case GPUDepthCompare::Less:
            return SDL_GPU_COMPAREOP_LESS;
        case GPUDepthCompare::LessOrEqual:
            return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        case GPUDepthCompare::Always:
            return SDL_GPU_COMPAREOP_ALWAYS;
    }
    return SDL_GPU_COMPAREOP_LESS;
}

SDL_GPUColorTargetBlendState to_sdl(GPUBlend blend, bool colorWrite)
{
    SDL_GPUColorTargetBlendState state{};
    state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    switch (blend) {
        case GPUBlend::None:
            break;
        case GPUBlend::Alpha:
            state.enable_blend = true;
            state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            break;
        case GPUBlend::Additive:
            state.enable_blend = true;
            state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            break;
    }
    if (!colorWrite) {
        state.enable_color_write_mask = true;
        state.color_write_mask = 0;
    }
    return state;
}

/** The pixels of a rectangle that lie in the target. */
GPURect clamped(const GPURect& rect, int width, int height)
{
    return rect_intersection(rect, GPURect{0, 0, width, height});
}

bool is_empty(const GPURect& rect)
{
    return rect.width <= 0 || rect.height <= 0;
}

std::uint32_t packed(Color c)
{
    return (static_cast<std::uint32_t>(c.r) << 24) | (static_cast<std::uint32_t>(c.g) << 16) | (static_cast<std::uint32_t>(c.b) << 8) | c.a;
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE STRUCTS
//=============================================================================================================

struct SDLGPURenderer::Impl
{
    struct Buffer
    {
        SDL_GPUBuffer* buffer = nullptr;
        std::uint32_t capacity = 0;
        std::uint64_t revision = 0;
    };

    struct Texture
    {
        SDL_GPUTexture* texture = nullptr;
        int width = 0;
        int height = 0;
        bool mipmaps = false;
        std::uint64_t revision = 0;
        bool linear = true;
    };

    struct Pipeline
    {
        SDL_GPUGraphicsPipeline* pipeline = nullptr;
        const SDLShaderPair* shader = nullptr;
    };

    /** A pending upload: bytes for a buffer or the pixels of a texture. */
    struct Upload
    {
        SDL_GPUBuffer* buffer = nullptr;
        SDL_GPUTexture* texture = nullptr;
        const std::byte* bytes = nullptr;
        std::uint32_t size = 0;
        int width = 0;
        int height = 0;
        bool mipmaps = false;
    };

    SDL_GPUDevice* device = nullptr;
    SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_INVALID;
    SDL_GPUTextureFormat depthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    std::shared_ptr<const FontSource> fonts;
    std::map<std::string, std::pair<SDL_GPUShader*, SDL_GPUShader*>, std::less<>> shaders;
    std::map<GpuHandle, Buffer> buffers;
    std::map<GpuHandle, Texture> textures;
    std::map<GpuHandle, Pipeline> pipelines;
    std::map<GpuHandle, Image> rasterized; /**< Figure textures rasterized for upload, by handle. */
    SDL_GPUSampler* linear = nullptr;
    SDL_GPUSampler* nearest = nullptr;
    SDL_GPUSampler* mipmapped = nullptr;
    SDL_GPUTexture* color = nullptr;
    SDL_GPUTexture* depth = nullptr;
    int width = 0;
    int height = 0;
    bool valid = false;            /**< Whether the color target holds the last frame. */
    bool fillQuadUploaded = false; /**< Whether the fill quad has its corners. */
    std::vector<GPURect> redrawn;

    // The fill of cleared rectangles: the screen overlay shader with a texel of the clear colour
    SDL_GPUGraphicsPipeline* fillPipeline = nullptr;
    SDL_GPUBuffer* fillQuad = nullptr;
    std::map<std::uint32_t, SDL_GPUTexture*> fillTexels;

    ~Impl()
    {
        release();
    }

    void release()
    {
        if (!device) {
            return;
        }
        for (auto& [handle, buffer] : buffers) {
            SDL_ReleaseGPUBuffer(device, buffer.buffer);
        }
        for (auto& [handle, texture] : textures) {
            SDL_ReleaseGPUTexture(device, texture.texture);
        }
        for (auto& [handle, pipeline] : pipelines) {
            SDL_ReleaseGPUGraphicsPipeline(device, pipeline.pipeline);
        }
        for (auto& [id, pair] : shaders) {
            SDL_ReleaseGPUShader(device, pair.first);
            SDL_ReleaseGPUShader(device, pair.second);
        }
        for (auto& [rgba, texel] : fillTexels) {
            SDL_ReleaseGPUTexture(device, texel);
        }
        buffers.clear();
        textures.clear();
        pipelines.clear();
        shaders.clear();
        fillTexels.clear();
        SDL_ReleaseGPUGraphicsPipeline(device, fillPipeline);
        SDL_ReleaseGPUBuffer(device, fillQuad);
        SDL_ReleaseGPUSampler(device, linear);
        SDL_ReleaseGPUSampler(device, nearest);
        SDL_ReleaseGPUSampler(device, mipmapped);
        SDL_ReleaseGPUTexture(device, color);
        SDL_ReleaseGPUTexture(device, depth);
        fillPipeline = nullptr;
        fillQuad = nullptr;
        linear = nearest = mipmapped = nullptr;
        color = depth = nullptr;
        valid = false;
    }

    SDL_GPUShader* create_shader(const SDLShaderStage& stage, SDL_GPUShaderStage kind, const std::string& id) const
    {
        SDL_GPUShaderCreateInfo info{};
        if ((format & SDL_GPU_SHADERFORMAT_MSL) != 0) {
            info.code = reinterpret_cast<const Uint8*>(stage.msl); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): SDL takes MSL source as bytes
            info.code_size = std::strlen(stage.msl);
            info.entrypoint = "main0";
            info.format = SDL_GPU_SHADERFORMAT_MSL;
        } else {
            const bool dxil = (format & SDL_GPU_SHADERFORMAT_DXIL) != 0;
            const std::span<const std::byte> words = dxil ? std::as_bytes(std::span(stage.dxil, stage.dxil_words))
                                                          : std::as_bytes(std::span(stage.spirv, stage.spirv_words));
            info.code = reinterpret_cast<const Uint8*>(words.data()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): SDL takes SPIR-V and DXIL as bytes
            info.code_size = words.size();
            info.entrypoint = "main";
            info.format = dxil ? SDL_GPU_SHADERFORMAT_DXIL : SDL_GPU_SHADERFORMAT_SPIRV;
        }
        info.stage = kind;
        info.num_samplers = static_cast<Uint32>(stage.sampler_count);
        info.num_uniform_buffers = static_cast<Uint32>(stage.uniform_count);
        SDL_GPUShader* shader = SDL_CreateGPUShader(device, &info);
        if (!shader) {
            SDL_LogWarn(SDL_LOG_CATEGORY_GPU, "SDLGPURenderer: shader %s: %s", id.c_str(), SDL_GetError());
        }
        return shader;
    }

    const std::pair<SDL_GPUShader*, SDL_GPUShader*>* shader_pair(const std::string& id)
    {
        if (const auto found = shaders.find(id); found != shaders.end()) {
            return found->second.first && found->second.second ? &found->second : nullptr;
        }
        std::pair<SDL_GPUShader*, SDL_GPUShader*> pair{nullptr, nullptr};
        if (const SDLShaderPair* source = find_shader(id)) {
            pair.first = create_shader(source->vertex, SDL_GPU_SHADERSTAGE_VERTEX, id);
            pair.second = create_shader(source->fragment, SDL_GPU_SHADERSTAGE_FRAGMENT, id);
        }
        const auto& stored = shaders[id] = pair;
        return stored.first && stored.second ? &stored : nullptr;
    }

    SDL_GPUGraphicsPipeline* create_pipeline(const GPUPipeline& source, const std::pair<SDL_GPUShader*, SDL_GPUShader*>& stages) const
    {
        std::vector<SDL_GPUVertexBufferDescription> bindings;
        bindings.reserve(source.bindings.size());
        for (std::size_t i = 0; i < source.bindings.size(); ++i) {
            SDL_GPUVertexBufferDescription description{};
            description.slot = static_cast<Uint32>(i);
            description.pitch = source.bindings[i].stride;
            description.input_rate = source.bindings[i].per_instance ? SDL_GPU_VERTEXINPUTRATE_INSTANCE : SDL_GPU_VERTEXINPUTRATE_VERTEX;
            bindings.push_back(description);
        }
        std::vector<SDL_GPUVertexAttribute> attributes;
        attributes.reserve(source.attributes.size());
        for (const GPUVertexAttribute& attribute : source.attributes) {
            SDL_GPUVertexAttribute a{};
            a.location = static_cast<Uint32>(attribute.location);
            a.buffer_slot = static_cast<Uint32>(attribute.binding);
            a.format = to_sdl(attribute.format);
            a.offset = attribute.offset;
            attributes.push_back(a);
        }
        SDL_GPUColorTargetDescription target{};
        target.format = kColorFormat;
        target.blend_state = to_sdl(source.blend, source.color_write);

        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = stages.first;
        info.fragment_shader = stages.second;
        info.vertex_input_state.vertex_buffer_descriptions = bindings.data();
        info.vertex_input_state.num_vertex_buffers = static_cast<Uint32>(bindings.size());
        info.vertex_input_state.vertex_attributes = attributes.data();
        info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attributes.size());
        info.primitive_type = to_sdl(source.topology);
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        info.rasterizer_state.cull_mode = source.cull == GPUCull::Back ? SDL_GPU_CULLMODE_BACK
            : source.cull == GPUCull::Front                            ? SDL_GPU_CULLMODE_FRONT
                                                                       : SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.front_face = source.front_counter_clockwise ? SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE : SDL_GPU_FRONTFACE_CLOCKWISE;
        info.rasterizer_state.enable_depth_clip = true;
        info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        info.depth_stencil_state.enable_depth_test = source.depth_test;
        info.depth_stencil_state.enable_depth_write = source.depth_write;
        info.depth_stencil_state.compare_op = source.depth_test ? to_sdl(source.depth_compare) : SDL_GPU_COMPAREOP_ALWAYS;
        info.target_info.color_target_descriptions = &target;
        info.target_info.num_color_targets = 1;
        info.target_info.depth_stencil_format = depthFormat;
        info.target_info.has_depth_stencil_target = true;
        SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
        if (!pipeline) {
            SDL_LogWarn(SDL_LOG_CATEGORY_GPU, "SDLGPURenderer: pipeline of %s: %s", source.shader.c_str(), SDL_GetError());
        }
        return pipeline;
    }

    const Pipeline* pipeline(GpuHandle handle, const GPUResources& resources)
    {
        const GPUPipeline* source = resources.pipeline(handle);
        if (!source) {
            return nullptr;
        }
        Pipeline& cached = pipelines[handle];
        if (!cached.pipeline) {
            const std::pair<SDL_GPUShader*, SDL_GPUShader*>* stages = shader_pair(source->shader);
            if (!stages) {
                return nullptr;
            }
            cached.pipeline = create_pipeline(*source, *stages);
            cached.shader = find_shader(source->shader);
        }
        return cached.pipeline ? &cached : nullptr;
    }

    bool ensure_targets(int w, int h)
    {
        if (color && w == width && h == height) {
            return true;
        }
        SDL_ReleaseGPUTexture(device, color);
        SDL_ReleaseGPUTexture(device, depth);
        color = depth = nullptr;
        valid = false;
        width = w;
        height = h;
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = kColorFormat;
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = static_cast<Uint32>(w);
        info.height = static_cast<Uint32>(h);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        color = SDL_CreateGPUTexture(device, &info);
        info.format = depthFormat;
        info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        depth = SDL_CreateGPUTexture(device, &info);
        return color && depth;
    }

    void ensure_fill()
    {
        if (fillPipeline) {
            return;
        }
        GPUPipeline fill;
        fill.shader = "screen_overlay";
        fill.bindings = {{4 * sizeof(float), false}};
        fill.attributes = {{0, 0, GPUVertexFormat::Float2, 0}, {1, 0, GPUVertexFormat::Float2, 2 * sizeof(float)}};
        fill.topology = GPUTopology::TriangleStrip;
        if (const std::pair<SDL_GPUShader*, SDL_GPUShader*>* stages = shader_pair(fill.shader)) {
            fillPipeline = create_pipeline(fill, *stages);
        }
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        info.size = 16 * sizeof(float);
        fillQuad = SDL_CreateGPUBuffer(device, &info);
    }

    SDL_GPUTexture* create_texture(int w, int h, bool mips)
    {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = kColorFormat;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | (mips ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : 0u);
        info.width = static_cast<Uint32>(std::max(w, 1));
        info.height = static_cast<Uint32>(std::max(h, 1));
        info.layer_count_or_depth = 1;
        info.num_levels = mips ? static_cast<Uint32>(std::floor(std::log2(std::max(std::max(w, h), 1)))) + 1 : 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        return SDL_CreateGPUTexture(device, &info);
    }

    void collect_uploads(const GPUFrame& frame, const GPUResources& resources, std::vector<Upload>& uploads);
    void upload(SDL_GPUCommandBuffer* cmd, const std::vector<Upload>& uploads);
    void fill(SDL_GPURenderPass* pass, const GPURect& rect, Color color);
    void draw(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const GPUDraw& draw, const GPUResources& resources, const GPURect& region);
};

//=============================================================================================================

void SDLGPURenderer::Impl::collect_uploads(const GPUFrame& frame, const GPUResources& resources, std::vector<Upload>& uploads)
{
    // Figure textures that changed are rasterized first, in parallel
    std::vector<std::pair<GpuHandle, const GPUTexture*>> figures;
    const auto handleTexture = [&](GpuHandle handle) {
        const GPUTexture* source = resources.texture(handle);
        if (!source) {
            return;
        }
        const Texture& cached = textures[handle];
        if (cached.texture && cached.revision == source->revision) {
            return;
        }
        if (std::holds_alternative<DisplayList>(source->content) &&
            std::ranges::none_of(figures, [handle](const auto& figure) {
                return figure.first == handle;
            })) {
            figures.emplace_back(handle, source);
        }
    };
    for (const GPUPass& pass : frame.passes) {
        for (const GPUDraw& draw : pass.draws) {
            for (const GPUTextureBinding& binding : draw.textures) {
                handleTexture(binding.texture);
            }
        }
    }
    std::vector<Image> images(figures.size());
    const FontSource* fontSource = fonts.get();
    mne::ThreadPool::global().parallel_for(0, figures.size(), [&](std::size_t i) {
        images[i] = to_rgba_image(std::get<DisplayList>(figures[i].second->content), figures[i].second->scale, fontSource);
    });
    for (std::size_t i = 0; i < figures.size(); ++i) {
        rasterized[figures[i].first] = std::move(images[i]);
    }

    for (const GPUPass& pass : frame.passes) {
        for (const GPUDraw& draw : pass.draws) {
            std::vector<GpuHandle> bufferHandles = draw.vertex_buffers;
            if (draw.index_buffer != 0) {
                bufferHandles.push_back(draw.index_buffer);
            }
            for (const GpuHandle handle : bufferHandles) {
                const GPUBuffer* source = resources.buffer(handle);
                if (!source || source->data.empty()) {
                    continue;
                }
                Buffer& cached = buffers[handle];
                if (cached.buffer && cached.revision == source->revision) {
                    continue;
                }
                const auto size = static_cast<std::uint32_t>(source->data.size());
                if (!cached.buffer || cached.capacity < size) {
                    SDL_ReleaseGPUBuffer(device, cached.buffer);
                    SDL_GPUBufferCreateInfo info{};
                    info.usage = source->usage == GPUBufferUsage::Vertex ? SDL_GPU_BUFFERUSAGE_VERTEX : SDL_GPU_BUFFERUSAGE_INDEX;
                    info.size = size;
                    cached.buffer = SDL_CreateGPUBuffer(device, &info);
                    cached.capacity = cached.buffer ? size : 0;
                }
                if (cached.buffer) {
                    cached.revision = source->revision;
                    uploads.push_back(Upload{cached.buffer, nullptr, source->data.data(), size, 0, 0, false});
                }
            }
            for (const GPUTextureBinding& binding : draw.textures) {
                const GPUTexture* source = resources.texture(binding.texture);
                if (!source) {
                    continue;
                }
                Texture& cached = textures[binding.texture];
                if (cached.texture && cached.revision == source->revision) {
                    continue;
                }
                const Image* pixels = std::get_if<Image>(&source->content);
                if (!pixels) {
                    const auto found = rasterized.find(binding.texture);
                    pixels = found != rasterized.end() ? &found->second : nullptr;
                }
                if (!pixels || pixels->width <= 0 || pixels->height <= 0) {
                    continue;
                }
                if (!cached.texture || cached.width != pixels->width || cached.height != pixels->height || cached.mipmaps != source->mipmaps) {
                    SDL_ReleaseGPUTexture(device, cached.texture);
                    cached.texture = create_texture(pixels->width, pixels->height, source->mipmaps);
                    cached.width = pixels->width;
                    cached.height = pixels->height;
                    cached.mipmaps = source->mipmaps;
                }
                cached.linear = source->linear_filter;
                if (cached.texture) {
                    cached.revision = source->revision;
                    const std::span<const std::byte> bytes = std::as_bytes(std::span(pixels->rgba));
                    uploads.push_back(Upload{nullptr, cached.texture, bytes.data(), static_cast<std::uint32_t>(bytes.size()), pixels->width, pixels->height,
                                             source->mipmaps});
                }
            }
        }
    }
}

//=============================================================================================================

void SDLGPURenderer::Impl::upload(SDL_GPUCommandBuffer* cmd, const std::vector<Upload>& uploads)
{
    if (uploads.empty()) {
        return;
    }
    std::uint64_t total = 0;
    for (const Upload& u : uploads) {
        // Texture rows are copied tightly; 16-byte alignment keeps every upload's offset valid
        total += (static_cast<std::uint64_t>(u.size) + 15u) & ~std::uint64_t{15};
    }
    if (total > std::numeric_limits<Uint32>::max()) {
        return;
    }
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = static_cast<Uint32>(total);
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &info);
    if (!transfer) {
        return;
    }
    auto* mapped = static_cast<std::byte*>(SDL_MapGPUTransferBuffer(device, transfer, false));
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return;
    }
    std::vector<Uint32> offsets;
    offsets.reserve(uploads.size());
    Uint32 offset = 0;
    for (const Upload& u : uploads) {
        offsets.push_back(offset);
        std::memcpy(mapped + offset, u.bytes, u.size);
        offset += (u.size + 15u) & ~15u;
    }
    SDL_UnmapGPUTransferBuffer(device, transfer);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    for (std::size_t i = 0; i < uploads.size(); ++i) {
        const Upload& u = uploads[i];
        if (u.buffer) {
            SDL_GPUTransferBufferLocation from{transfer, offsets[i]};
            SDL_GPUBufferRegion to{u.buffer, 0, u.size};
            SDL_UploadToGPUBuffer(copy, &from, &to, true);
        } else {
            SDL_GPUTextureTransferInfo from{};
            from.transfer_buffer = transfer;
            from.offset = offsets[i];
            from.pixels_per_row = static_cast<Uint32>(u.width);
            from.rows_per_layer = static_cast<Uint32>(u.height);
            SDL_GPUTextureRegion to{};
            to.texture = u.texture;
            to.w = static_cast<Uint32>(u.width);
            to.h = static_cast<Uint32>(u.height);
            to.d = 1;
            SDL_UploadToGPUTexture(copy, &from, &to, true);
        }
    }
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    for (const Upload& u : uploads) {
        if (u.texture && u.mipmaps) {
            SDL_GenerateMipmapsForGPUTexture(cmd, u.texture);
        }
    }
}

//=============================================================================================================

void SDLGPURenderer::Impl::fill(SDL_GPURenderPass* pass, const GPURect& rect, Color c)
{
    const auto texel = fillTexels.find(packed(c));
    if (texel == fillTexels.end() || !texel->second || !fillPipeline || !fillQuad) {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, fillPipeline);
    const SDL_GPUViewport viewport{static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width), static_cast<float>(rect.height), 0.f, 1.f};
    SDL_SetGPUViewport(pass, &viewport);
    const SDL_Rect scissor{rect.x, rect.y, rect.width, rect.height};
    SDL_SetGPUScissor(pass, &scissor);
    const SDL_GPUBufferBinding quad{fillQuad, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &quad, 1);
    const SDL_GPUTextureSamplerBinding sampler{texel->second, nearest};
    SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
    SDL_DrawGPUPrimitives(pass, 4, 1, 0, 0);
}

//=============================================================================================================

void SDLGPURenderer::Impl::draw(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const GPUDraw& d, const GPUResources& resources, const GPURect& region)
{
    if (d.count == 0) {
        return;
    }
    const GPURect viewport = d.viewport.value_or(GPURect{0, 0, width, height});
    GPURect scissor = rect_intersection(region, viewport);
    if (d.scissor) {
        scissor = rect_intersection(scissor, *d.scissor);
    }
    scissor = clamped(scissor, width, height);
    if (is_empty(scissor)) {
        return;
    }
    const Pipeline* p = pipeline(d.pipeline, resources);
    if (!p || !p->shader) {
        return;
    }
    std::array<SDL_GPUBufferBinding, 8> vertexBindings{};
    if (d.vertex_buffers.size() > vertexBindings.size()) {
        return;
    }
    for (std::size_t i = 0; i < d.vertex_buffers.size(); ++i) {
        const auto found = buffers.find(d.vertex_buffers[i]);
        if (found == buffers.end() || !found->second.buffer) {
            return;
        }
        vertexBindings[i] = SDL_GPUBufferBinding{found->second.buffer, 0};
    }
    const GPUBuffer* indexSource = d.index_buffer != 0 ? resources.buffer(d.index_buffer) : nullptr;
    SDL_GPUBuffer* indexBuffer = nullptr;
    if (d.index_buffer != 0) {
        const auto found = buffers.find(d.index_buffer);
        if (!indexSource || found == buffers.end() || !found->second.buffer) {
            return;
        }
        indexBuffer = found->second.buffer;
    }
    // Samplers of each stage by their slot
    const auto bindSamplers = [&](const SDLShaderStage& stage, bool vertexStage) {
        std::array<SDL_GPUTextureSamplerBinding, 4> bound{};
        for (int slot = 0; slot < stage.sampler_count; ++slot) {
            const auto binding = std::ranges::find_if(d.textures, [&stage, slot](const GPUTextureBinding& t) {
                return t.binding == stage.samplers[static_cast<std::size_t>(slot)];
            });
            if (binding == d.textures.end()) {
                return false;
            }
            const auto found = textures.find(binding->texture);
            if (found == textures.end() || !found->second.texture) {
                return false;
            }
            const Texture& t = found->second;
            bound[static_cast<std::size_t>(slot)] = SDL_GPUTextureSamplerBinding{t.texture, t.mipmaps ? mipmapped : (t.linear ? linear : nearest)};
        }
        if (stage.sampler_count > 0) {
            if (vertexStage) {
                SDL_BindGPUVertexSamplers(pass, 0, bound.data(), static_cast<Uint32>(stage.sampler_count));
            } else {
                SDL_BindGPUFragmentSamplers(pass, 0, bound.data(), static_cast<Uint32>(stage.sampler_count));
            }
        }
        return true;
    };
    const auto pushUniforms = [&](const SDLShaderStage& stage, bool vertexStage) {
        for (int slot = 0; slot < stage.uniform_count; ++slot) {
            const auto block = std::ranges::find_if(d.uniforms, [&stage, slot](const GPUUniformBlock& b) {
                return b.binding == stage.uniforms[static_cast<std::size_t>(slot)];
            });
            if (block == d.uniforms.end()) {
                return false;
            }
            if (vertexStage) {
                SDL_PushGPUVertexUniformData(cmd, static_cast<Uint32>(slot), block->data.data(), static_cast<Uint32>(block->data.size()));
            } else {
                SDL_PushGPUFragmentUniformData(cmd, static_cast<Uint32>(slot), block->data.data(), static_cast<Uint32>(block->data.size()));
            }
        }
        return true;
    };

    SDL_BindGPUGraphicsPipeline(pass, p->pipeline);
    if (!bindSamplers(p->shader->vertex, true) || !bindSamplers(p->shader->fragment, false) || !pushUniforms(p->shader->vertex, true) ||
        !pushUniforms(p->shader->fragment, false)) {
        return;
    }
    const SDL_GPUViewport vp{static_cast<float>(viewport.x), static_cast<float>(viewport.y), static_cast<float>(viewport.width), static_cast<float>(viewport.height), 0.f, 1.f};
    SDL_SetGPUViewport(pass, &vp);
    const SDL_Rect clip{scissor.x, scissor.y, scissor.width, scissor.height};
    SDL_SetGPUScissor(pass, &clip);
    if (!d.vertex_buffers.empty()) {
        SDL_BindGPUVertexBuffers(pass, 0, vertexBindings.data(), static_cast<Uint32>(d.vertex_buffers.size()));
    }
    if (indexBuffer) {
        const SDL_GPUBufferBinding indices{indexBuffer, 0};
        SDL_BindGPUIndexBuffer(pass, &indices, indexSource->usage == GPUBufferUsage::Index16 ? SDL_GPU_INDEXELEMENTSIZE_16BIT : SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_DrawGPUIndexedPrimitives(pass, d.count, d.instance_count, d.first, 0, 0);
    } else {
        SDL_DrawGPUPrimitives(pass, d.count, d.instance_count, d.first, 0);
    }
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

unsigned int SDLGPURenderer::shader_formats()
{
    return SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_DXIL;
}

//=============================================================================================================

SDLGPURenderer::SDLGPURenderer(SDL_GPUDevice* device)
: m_impl(std::make_unique<Impl>())
{
    Impl& d = *m_impl;
    d.device = device;
    if (!device) {
        return;
    }
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
    // Metal takes MSL, Direct3D 12 DXIL and Vulkan SPIR-V; a device offers one of them for our shaders
    if ((formats & SDL_GPU_SHADERFORMAT_MSL) != 0) {
        d.format = SDL_GPU_SHADERFORMAT_MSL;
    } else if ((formats & SDL_GPU_SHADERFORMAT_DXIL) != 0) {
        d.format = SDL_GPU_SHADERFORMAT_DXIL;
    } else {
        d.format = SDL_GPU_SHADERFORMAT_SPIRV;
    }
    d.depthFormat = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
        ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT
        : SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    SDL_GPUSamplerCreateInfo sampler{};
    sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.min_filter = SDL_GPU_FILTER_LINEAR;
    sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampler.max_lod = 0.f;
    d.linear = SDL_CreateGPUSampler(device, &sampler);
    sampler.min_filter = SDL_GPU_FILTER_NEAREST;
    sampler.mag_filter = SDL_GPU_FILTER_NEAREST;
    d.nearest = SDL_CreateGPUSampler(device, &sampler);
    sampler.min_filter = SDL_GPU_FILTER_LINEAR;
    sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    sampler.max_lod = 1000.f;
    d.mipmapped = SDL_CreateGPUSampler(device, &sampler);
}

//=============================================================================================================

SDLGPURenderer::~SDLGPURenderer() = default;

//=============================================================================================================

GPUFrameTarget SDLGPURenderer::frame_target(int pixel_width, int pixel_height, double device_pixel_ratio)
{
    GPUFrameTarget target;
    target.pixel_width = pixel_width;
    target.pixel_height = pixel_height;
    target.device_pixel_ratio = device_pixel_ratio;
    // Clip space as in OpenGL, but depth from 0 to 1
    target.clip_correction(2, 2) = 0.5f;
    target.clip_correction(2, 3) = 0.5f;
    return target;
}

//=============================================================================================================

void SDLGPURenderer::set_fonts(std::shared_ptr<const FontSource> fonts)
{
    if (fonts != m_impl->fonts) {
        m_impl->fonts = std::move(fonts);
        // Figure textures are rasterized again with the new fonts
        for (auto& [handle, texture] : m_impl->textures) {
            texture.revision = 0;
        }
    }
}

//=============================================================================================================

bool SDLGPURenderer::render(SDL_GPUCommandBuffer* command_buffer, const GPUFrame& frame, const GPUResources& resources)
{
    Impl& d = *m_impl;
    d.redrawn.clear();
    if (!d.device || !command_buffer || frame.pixel_width <= 0 || frame.pixel_height <= 0) {
        return false;
    }
    const bool wasValid = d.valid && d.width == frame.pixel_width && d.height == frame.pixel_height;
    if (!d.ensure_targets(frame.pixel_width, frame.pixel_height)) {
        return false;
    }
    d.ensure_fill();
    const GPURect whole{0, 0, d.width, d.height};
    if (!wasValid || !frame.damage) {
        add_damage(d.redrawn, whole);
    } else {
        for (const GPURect& rect : *frame.damage) {
            add_damage(d.redrawn, rect_intersection(rect, whole));
        }
    }
    d.valid = true;
    if (d.redrawn.empty()) {
        return true;
    }

    // Uploads: changed buffers and textures, the fill quad and the texels of the clear colours
    std::vector<Impl::Upload> uploads;
    d.collect_uploads(frame, resources, uploads);
    static constexpr std::array<float, 16> kQuad = {-1.f, 1.f, 0.f, 0.f, -1.f, -1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 1.f, -1.f, 1.f, 1.f};
    std::vector<std::array<std::uint8_t, 4>> texels;
    texels.reserve(frame.passes.size());
    if (d.fillQuad && !d.fillQuadUploaded) {
        uploads.push_back(Impl::Upload{d.fillQuad, nullptr, std::as_bytes(std::span(kQuad)).data(), sizeof(kQuad), 0, 0, false});
        d.fillQuadUploaded = true;
    }
    for (const GPUPass& pass : frame.passes) {
        if (!pass.clear_color) {
            continue;
        }
        SDL_GPUTexture*& texel = d.fillTexels[packed(*pass.clear_color)];
        if (!texel) {
            texel = d.create_texture(1, 1, false);
            texels.push_back({pass.clear_color->r, pass.clear_color->g, pass.clear_color->b, pass.clear_color->a});
            if (texel) {
                uploads.push_back(Impl::Upload{nullptr, texel, std::as_bytes(std::span(texels.back())).data(), 4, 1, 1, false});
            }
        }
    }
    d.upload(command_buffer, uploads);
    d.rasterized.clear();

    bool first = true;
    for (const GPUPass& pass : frame.passes) {
        SDL_GPUColorTargetInfo colorTarget{};
        colorTarget.texture = d.color;
        colorTarget.load_op = SDL_GPU_LOADOP_LOAD;
        colorTarget.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo depthTarget{};
        depthTarget.texture = d.depth;
        depthTarget.clear_depth = 1.f;
        depthTarget.load_op = pass.clear_depth || first ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depthTarget.store_op = SDL_GPU_STOREOP_STORE;
        depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        first = false;
        SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass(command_buffer, &colorTarget, 1, &depthTarget);
        if (!renderPass) {
            d.valid = false;
            return false;
        }
        for (const GPURect& region : d.redrawn) {
            if (pass.clear_color) {
                d.fill(renderPass, region, *pass.clear_color);
            }
            for (const GPUDraw& draw : pass.draws) {
                d.draw(renderPass, command_buffer, draw, resources, region);
            }
        }
        SDL_EndGPURenderPass(renderPass);
    }
    return true;
}

//=============================================================================================================

const std::vector<GPURect>& SDLGPURenderer::redrawn() const
{
    return m_impl->redrawn;
}

//=============================================================================================================

void SDLGPURenderer::present(SDL_GPUCommandBuffer* command_buffer, SDL_GPUTexture* texture, int width, int height)
{
    const Impl& d = *m_impl;
    if (!command_buffer || !texture || !d.color || width <= 0 || height <= 0) {
        return;
    }
    SDL_GPUBlitInfo blit{};
    blit.source.texture = d.color;
    blit.source.w = static_cast<Uint32>(d.width);
    blit.source.h = static_cast<Uint32>(d.height);
    blit.destination.texture = texture;
    blit.destination.w = static_cast<Uint32>(width);
    blit.destination.h = static_cast<Uint32>(height);
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(command_buffer, &blit);
}

//=============================================================================================================

Image SDLGPURenderer::download()
{
    Impl& d = *m_impl;
    if (!d.device || !d.color) {
        return {};
    }
    const auto bytes = static_cast<Uint32>(d.width * d.height * 4);
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = bytes;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(d.device, &info);
    SDL_GPUCommandBuffer* cmd = transfer ? SDL_AcquireGPUCommandBuffer(d.device) : nullptr;
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(d.device, transfer);
        return {};
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion from{};
    from.texture = d.color;
    from.w = static_cast<Uint32>(d.width);
    from.h = static_cast<Uint32>(d.height);
    from.d = 1;
    SDL_GPUTextureTransferInfo to{};
    to.transfer_buffer = transfer;
    to.pixels_per_row = static_cast<Uint32>(d.width);
    to.rows_per_layer = static_cast<Uint32>(d.height);
    SDL_DownloadFromGPUTexture(copy, &from, &to);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    Image image;
    if (fence && SDL_WaitForGPUFences(d.device, true, &fence, 1)) {
        if (const auto* mapped = static_cast<const std::uint8_t*>(SDL_MapGPUTransferBuffer(d.device, transfer, false))) {
            image = Image::transparent(d.width, d.height);
            std::memcpy(image.rgba.data(), mapped, bytes);
            SDL_UnmapGPUTransferBuffer(d.device, transfer);
        }
    }
    SDL_ReleaseGPUFence(d.device, fence);
    SDL_ReleaseGPUTransferBuffer(d.device, transfer);
    return image;
}

//=============================================================================================================

std::vector<std::string> SDLGPURenderer::missing_shaders(const GPUFrame& frame, const GPUResources& resources)
{
    std::vector<std::string> missing;
    for (const GPUPass& pass : frame.passes) {
        for (const GPUDraw& draw : pass.draws) {
            const GPUPipeline* pipeline = resources.pipeline(draw.pipeline);
            if (pipeline && !find_shader(pipeline->shader) && std::ranges::find(missing, pipeline->shader) == missing.end()) {
                missing.push_back(pipeline->shader);
            }
        }
    }
    return missing;
}

//=============================================================================================================

std::string SDLGPURenderer::backend_name() const
{
    const Impl& d = *m_impl;
    if (!d.device) {
        return {};
    }
    const char* driver = SDL_GetGPUDeviceDriver(d.device);
    const char* format = "/spirv";
    if ((d.format & SDL_GPU_SHADERFORMAT_MSL) != 0) {
        format = "/msl";
    } else if ((d.format & SDL_GPU_SHADERFORMAT_DXIL) != 0) {
        format = "/dxil";
    }
    return std::string(driver ? driver : "?") + format;
}
