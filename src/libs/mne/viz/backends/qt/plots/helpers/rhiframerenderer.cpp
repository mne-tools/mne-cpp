//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     rhiframerenderer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    RhiFrameRenderer definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "rhiframerenderer.h"

#include "scenepainter.h"
#include <mne/base/log.h>
#include <rhi/qrhi.h>
#include <rhi/qshader.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QFile>
#include <QFont>
#include <QImage>
#include <QPainter>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz::qt;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC HELPERS
//=============================================================================================================

namespace
{

constexpr auto kAllStages = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;

QRhiVertexInputAttribute::Format toRhi(GPUVertexFormat format)
{
    switch (format) {
        case GPUVertexFormat::Float:
            return QRhiVertexInputAttribute::Float;
        case GPUVertexFormat::Float2:
            return QRhiVertexInputAttribute::Float2;
        case GPUVertexFormat::Float3:
            return QRhiVertexInputAttribute::Float3;
        case GPUVertexFormat::Float4:
            return QRhiVertexInputAttribute::Float4;
        case GPUVertexFormat::UNormByte4:
            return QRhiVertexInputAttribute::UNormByte4;
    }
    return QRhiVertexInputAttribute::Float;
}

QRhiGraphicsPipeline::Topology toRhi(GPUTopology topology)
{
    switch (topology) {
        case GPUTopology::Triangles:
            return QRhiGraphicsPipeline::Triangles;
        case GPUTopology::TriangleStrip:
            return QRhiGraphicsPipeline::TriangleStrip;
        case GPUTopology::Lines:
            return QRhiGraphicsPipeline::Lines;
        case GPUTopology::LineStrip:
            return QRhiGraphicsPipeline::LineStrip;
        case GPUTopology::Points:
            return QRhiGraphicsPipeline::Points;
    }
    return QRhiGraphicsPipeline::Triangles;
}

QRhiGraphicsPipeline::CompareOp toRhi(GPUDepthCompare compare)
{
    switch (compare) {
        case GPUDepthCompare::Less:
            return QRhiGraphicsPipeline::Less;
        case GPUDepthCompare::LessOrEqual:
            return QRhiGraphicsPipeline::LessOrEqual;
        case GPUDepthCompare::Always:
            return QRhiGraphicsPipeline::Always;
    }
    return QRhiGraphicsPipeline::Less;
}

QRhiGraphicsPipeline::TargetBlend toRhi(GPUBlend blend, bool colorWrite)
{
    QRhiGraphicsPipeline::TargetBlend target;
    if (!colorWrite) {
        target.colorWrite = {};
    }
    switch (blend) {
        case GPUBlend::None:
            break;
        case GPUBlend::Alpha:
            target.enable = true;
            target.srcColor = QRhiGraphicsPipeline::SrcAlpha;
            target.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            target.srcAlpha = QRhiGraphicsPipeline::One;
            target.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            break;
        case GPUBlend::Additive:
            target.enable = true;
            target.srcColor = QRhiGraphicsPipeline::SrcAlpha;
            target.dstColor = QRhiGraphicsPipeline::One;
            target.srcAlpha = QRhiGraphicsPipeline::One;
            target.dstAlpha = QRhiGraphicsPipeline::One;
            break;
    }
    return target;
}

QShader loadShader(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QShader::fromSerialized(file.readAll());
}

QColor to_qcolor(const Color& color)
{
    return QColor(color.r, color.g, color.b, color.a);
}

} // namespace

//=============================================================================================================
// DEFINE PRIVATE STRUCTS
//=============================================================================================================

struct RhiFrameRenderer::Impl
{
    struct Buffer
    {
        std::unique_ptr<QRhiBuffer> buffer;
        std::uint64_t revision = 0;
        int uploads = 0;
    };

    struct Texture
    {
        std::unique_ptr<QRhiTexture> texture;
        std::uint64_t revision = 0;
        QSize size;
        std::uint64_t serial = 0; /**< Changes whenever the QRhi texture is created again. */
        bool mipmaps = false;     /**< Whether the texture has mipmaps. */
        QImage image;             /**< What was uploaded last. */
    };

    struct Bindings
    {
        std::unique_ptr<QRhiShaderResourceBindings> srb;
        bool used = false;
    };

    struct Pipeline
    {
        std::unique_ptr<QRhiGraphicsPipeline> pipeline;
        std::vector<std::uint32_t> renderPassFormat;
        int sampleCount = 0;
    };

    std::vector<std::string> prefixes;
    QFont font;
    QRhi* rhi = nullptr;
    std::map<GpuHandle, Buffer> buffers;
    std::map<GpuHandle, Texture> textures;
    std::map<GpuHandle, Pipeline> pipelines;
    std::map<std::string, Bindings> bindings; /**< By pipeline, uniform buffer, blocks and textures. */
    std::unique_ptr<QRhiBuffer> uniforms;
    std::uint64_t serial = 0; /**< Last serial handed to a uniform buffer or texture. */
    std::uint64_t uniformsSerial = 0;
    std::unique_ptr<QRhiSampler> linearSampler;
    std::unique_ptr<QRhiSampler> nearestSampler;
    std::unique_ptr<QRhiSampler> mipmapSampler;
    std::map<std::string, std::pair<QShader, QShader>> shaders;

    // Incremental rendering: the frames are drawn into a texture kept between frames, which is copied to the target
    std::unique_ptr<QRhiTexture> kept;
    std::unique_ptr<QRhiTextureRenderTarget> keptTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> keptPass;
    std::unique_ptr<QRhiRenderBuffer> keptDepth;
    bool keptValid = false;
    std::vector<GPURect> redrawn;

    // Fills of the cleared rectangles, from a resource store of their own and drawn by a renderer of their own
    std::unique_ptr<Impl> fills;
    GPUResources fillResources;
    GpuHandle fillPipeline = 0;
    GpuHandle fillQuad = 0;
    std::map<std::uint32_t, GpuHandle> fillTexels;

    void release()
    {
        bindings.clear();
        pipelines.clear();
        buffers.clear();
        textures.clear();
        uniforms.reset();
        linearSampler.reset();
        nearestSampler.reset();
        mipmapSampler.reset();
        keptTarget.reset();
        keptPass.reset();
        keptDepth.reset();
        kept.reset();
        keptValid = false;
        if (fills) {
            fills->release();
        }
        rhi = nullptr;
    }

    void ensureSamplers()
    {
        if (linearSampler) {
            return;
        }
        linearSampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None, QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        linearSampler->create();
        nearestSampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None, QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        nearestSampler->create();
        mipmapSampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        mipmapSampler->create();
    }

    QRhiRenderTarget* keptRenderTarget(QRhiRenderTarget* target);
    GPUDraw fillDraw(const GPURect& rect, Color color);

    QRhiBuffer* buffer(GpuHandle handle, const GPUResources& resources, QRhiResourceUpdateBatch* batch);
    QRhiTexture* texture(GpuHandle handle, const GPUResources& resources, QRhiResourceUpdateBatch* batch);
    const std::pair<QShader, QShader>* shaderPair(const std::string& id);
    QRhiShaderResourceBindings* shaderBindings(const GPUDraw& draw, const std::vector<quint32>& blockSizes,
                                               const GPUResources& resources, QRhiResourceUpdateBatch* batch);
    QRhiGraphicsPipeline* pipeline(GpuHandle handle, const GPUResources& resources, QRhiRenderTarget* target,
                                   QRhiShaderResourceBindings* layout);
};

//=============================================================================================================

QRhiBuffer* RhiFrameRenderer::Impl::buffer(GpuHandle handle, const GPUResources& resources, QRhiResourceUpdateBatch* batch)
{
    const GPUBuffer* source = resources.buffer(handle);
    if (!source || source->data.empty()) {
        return nullptr;
    }
    Buffer& cached = buffers[handle];
    if (cached.buffer && cached.revision == source->revision) {
        return cached.buffer.get();
    }
    const auto size = static_cast<quint32>(source->data.size());
    const QRhiBuffer::UsageFlags usage = source->usage == GPUBufferUsage::Vertex ? QRhiBuffer::VertexBuffer : QRhiBuffer::IndexBuffer;
    // Buffers that change after their first upload become dynamic, e.g. streamed trace vertices
    const QRhiBuffer::Type type = cached.uploads > 0 ? QRhiBuffer::Dynamic : QRhiBuffer::Static;
    if (!cached.buffer || cached.buffer->size() < size || cached.buffer->type() != type) {
        cached.buffer.reset(rhi->newBuffer(type, usage, size));
        if (!cached.buffer->create()) {
            mne::Log::warning("RhiFrameRenderer: cannot create a buffer of {} bytes", size);
            cached.buffer.reset();
            return nullptr;
        }
    }
    if (type == QRhiBuffer::Dynamic) {
        batch->updateDynamicBuffer(cached.buffer.get(), 0, size, source->data.data());
    } else {
        batch->uploadStaticBuffer(cached.buffer.get(), 0, size, source->data.data());
    }
    cached.revision = source->revision;
    ++cached.uploads;
    return cached.buffer.get();
}

//=============================================================================================================

QRhiTexture* RhiFrameRenderer::Impl::texture(GpuHandle handle, const GPUResources& resources, QRhiResourceUpdateBatch* batch)
{
    const GPUTexture* source = resources.texture(handle);
    if (!source) {
        return nullptr;
    }
    Texture& cached = textures[handle];
    if (cached.texture && cached.revision == source->revision) {
        return cached.texture.get();
    }
    const QSize size(std::max(source->pixel_width(), 1), std::max(source->pixel_height(), 1));
    QImage image;
    if (const Image* pixels = std::get_if<Image>(&source->content)) {
        image = QImage(size, QImage::Format_RGBA8888);
        image.fill(Qt::transparent);
        if (pixels->width > 0 && pixels->height > 0) {
            for (int y = 0; y < pixels->height; ++y) {
                std::memcpy(image.scanLine(y), pixels->rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(pixels->width) * 4,
                            static_cast<std::size_t>(pixels->width) * 4);
            }
        }
    } else {
        image = QImage(size, QImage::Format_RGBA8888);
        image.setDevicePixelRatio(source->scale);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, false);
        paint_scene(painter, std::get<DisplayList>(source->content), font);
    }
    if (!cached.texture || cached.size != size || cached.mipmaps != source->mipmaps) {
        const QRhiTexture::Flags flags = source->mipmaps ? QRhiTexture::Flags(QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips) : QRhiTexture::Flags();
        cached.texture.reset(rhi->newTexture(QRhiTexture::RGBA8, size, 1, flags));
        if (!cached.texture->create()) {
            cached.texture.reset();
            return nullptr;
        }
        cached.size = size;
        cached.mipmaps = source->mipmaps;
        cached.serial = ++serial;
    }
    batch->uploadTexture(cached.texture.get(), QRhiTextureUploadEntry(0, 0, QRhiTextureSubresourceUploadDescription(image)));
    if (source->mipmaps) {
        batch->generateMips(cached.texture.get());
    }
    cached.revision = source->revision;
    cached.image = std::move(image);
    return cached.texture.get();
}

//=============================================================================================================

const std::pair<QShader, QShader>* RhiFrameRenderer::Impl::shaderPair(const std::string& id)
{
    const auto found = shaders.find(id);
    if (found != shaders.end()) {
        return found->second.first.isValid() ? &found->second : nullptr;
    }
    std::pair<QShader, QShader> pair;
    for (const std::string& prefix : prefixes) {
        pair = {loadShader(QString::fromStdString(prefix + id + ".vert.qsb")), loadShader(QString::fromStdString(prefix + id + ".frag.qsb"))};
        if (pair.first.isValid() && pair.second.isValid()) {
            break;
        }
    }
    if (!pair.first.isValid() || !pair.second.isValid()) {
        mne::Log::warning("RhiFrameRenderer: no shaders for '{}'", id);
        pair = {};
    }
    const auto& stored = shaders[id] = pair;
    return stored.first.isValid() ? &stored : nullptr;
}

//=============================================================================================================

QRhiShaderResourceBindings* RhiFrameRenderer::Impl::shaderBindings(const GPUDraw& draw, const std::vector<quint32>& blockSizes,
                                                                   const GPUResources& resources, QRhiResourceUpdateBatch* batch)
{
    std::string key = std::to_string(draw.pipeline) + "|b" + std::to_string(uniformsSerial);
    std::vector<QRhiShaderResourceBinding> list;
    for (std::size_t i = 0; i < draw.uniforms.size(); ++i) {
        key += "|u" + std::to_string(draw.uniforms[i].binding) + ":" + std::to_string(blockSizes[i]);
        list.push_back(QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(draw.uniforms[i].binding, kAllStages, uniforms.get(), blockSizes[i]));
    }
    for (const GPUTextureBinding& binding : draw.textures) {
        QRhiTexture* tex = texture(binding.texture, resources, batch);
        const GPUTexture* source = resources.texture(binding.texture);
        if (!tex || !source) {
            return nullptr;
        }
        key += "|t" + std::to_string(binding.binding) + ":" + std::to_string(textures[binding.texture].serial);
        list.push_back(QRhiShaderResourceBinding::sampledTexture(binding.binding, kAllStages, tex,
                                                                 source->mipmaps             ? mipmapSampler.get()
                                                                     : source->linear_filter ? linearSampler.get()
                                                                                             : nearestSampler.get()));
    }
    Bindings& entry = bindings[key];
    entry.used = true;
    std::unique_ptr<QRhiShaderResourceBindings>& srb = entry.srb;
    if (!srb) {
        srb.reset(rhi->newShaderResourceBindings());
        srb->setBindings(list.begin(), list.end());
        if (!srb->create()) {
            srb.reset();
            return nullptr;
        }
    }
    return srb.get();
}

//=============================================================================================================

QRhiGraphicsPipeline* RhiFrameRenderer::Impl::pipeline(GpuHandle handle, const GPUResources& resources, QRhiRenderTarget* target,
                                                       QRhiShaderResourceBindings* layout)
{
    const GPUPipeline* source = resources.pipeline(handle);
    if (!source) {
        return nullptr;
    }
    Pipeline& cached = pipelines[handle];
    const QVector<quint32> serialized = target->renderPassDescriptor()->serializedFormat();
    const std::vector<std::uint32_t> format(serialized.begin(), serialized.end());
    if (cached.pipeline && cached.renderPassFormat == format && cached.sampleCount == target->sampleCount()) {
        return cached.pipeline.get();
    }
    const std::pair<QShader, QShader>* stages = shaderPair(source->shader);
    if (!stages) {
        return nullptr;
    }

    std::unique_ptr<QRhiGraphicsPipeline> created(rhi->newGraphicsPipeline());
    created->setShaderStages({{QRhiShaderStage::Vertex, stages->first}, {QRhiShaderStage::Fragment, stages->second}});
    QRhiVertexInputLayout inputLayout;
    std::vector<QRhiVertexInputBinding> inputBindings;
    inputBindings.reserve(source->bindings.size());
    for (const GPUVertexBinding& binding : source->bindings) {
        inputBindings.emplace_back(binding.stride, binding.per_instance ? QRhiVertexInputBinding::PerInstance : QRhiVertexInputBinding::PerVertex);
    }
    std::vector<QRhiVertexInputAttribute> attributes;
    attributes.reserve(source->attributes.size());
    for (const GPUVertexAttribute& attribute : source->attributes) {
        attributes.emplace_back(attribute.binding, attribute.location, toRhi(attribute.format), attribute.offset);
    }
    inputLayout.setBindings(inputBindings.begin(), inputBindings.end());
    inputLayout.setAttributes(attributes.begin(), attributes.end());
    created->setVertexInputLayout(inputLayout);
    created->setTopology(toRhi(source->topology));
    created->setTargetBlends({toRhi(source->blend, source->color_write)});
    created->setCullMode(source->cull == GPUCull::Back        ? QRhiGraphicsPipeline::Back
                             : source->cull == GPUCull::Front ? QRhiGraphicsPipeline::Front
                                                              : QRhiGraphicsPipeline::None);
    created->setFrontFace(source->front_counter_clockwise ? QRhiGraphicsPipeline::CCW : QRhiGraphicsPipeline::CW);
    created->setDepthTest(source->depth_test);
    created->setDepthWrite(source->depth_write);
    created->setDepthOp(toRhi(source->depth_compare));
    created->setFlags(QRhiGraphicsPipeline::UsesScissor);
    created->setSampleCount(target->sampleCount());
    created->setShaderResourceBindings(layout);
    created->setRenderPassDescriptor(target->renderPassDescriptor());
    if (!created->create()) {
        mne::Log::warning("RhiFrameRenderer: cannot create the pipeline of '{}'", source->shader);
        return nullptr;
    }
    cached.pipeline = std::move(created);
    cached.renderPassFormat = format;
    cached.sampleCount = target->sampleCount();
    return cached.pipeline.get();
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RhiFrameRenderer::RhiFrameRenderer()
: m_pImpl(std::make_unique<Impl>())
{
}

//=============================================================================================================

RhiFrameRenderer::~RhiFrameRenderer() = default;

//=============================================================================================================

void RhiFrameRenderer::addShaderPrefix(const std::string& prefix)
{
    if (std::find(m_pImpl->prefixes.begin(), m_pImpl->prefixes.end(), prefix) == m_pImpl->prefixes.end()) {
        m_pImpl->prefixes.push_back(prefix);
        if (m_pImpl->fills) {
            m_pImpl->fills->prefixes = m_pImpl->prefixes;
        }
    }
}

//=============================================================================================================

void RhiFrameRenderer::setFont(const QFont& font)
{
    if (font != m_pImpl->font) {
        m_pImpl->font = font;
        // Figure textures are painted again with the new font
        for (auto& [handle, texture] : m_pImpl->textures) {
            texture.revision = 0;
        }
    }
}

//=============================================================================================================

GPUFrameTarget RhiFrameRenderer::frameTarget(QRhi* rhi, QRhiRenderTarget* target, double devicePixelRatio)
{
    GPUFrameTarget result;
    if (target) {
        result.pixel_width = target->pixelSize().width();
        result.pixel_height = target->pixelSize().height();
    }
    result.device_pixel_ratio = devicePixelRatio;
    if (rhi) {
        const QMatrix4x4 correction = rhi->clipSpaceCorrMatrix();
        for (int row = 0; row < 4; ++row) {
            for (int column = 0; column < 4; ++column) {
                result.clip_correction(row, column) = correction(row, column);
            }
        }
    }
    return result;
}

//=============================================================================================================

QRhiRenderTarget* RhiFrameRenderer::Impl::keptRenderTarget(QRhiRenderTarget* target)
{
    // Only a single-sampled texture target can take a copy of the kept texture
    if (target->resourceType() != QRhiResource::TextureRenderTarget || target->sampleCount() != 1) {
        return nullptr;
    }
    const auto* textureTarget = static_cast<QRhiTextureRenderTarget*>(target);
    const QRhiColorAttachment* attachment = textureTarget->description().cbeginColorAttachments();
    if (!attachment || !attachment->texture()) {
        return nullptr;
    }
    const QSize size = target->pixelSize();
    const QRhiTexture::Format format = attachment->texture()->format();
    if (kept && kept->pixelSize() == size && kept->format() == format) {
        return keptTarget.get();
    }
    keptTarget.reset();
    keptPass.reset();
    keptDepth.reset();
    keptValid = false;
    kept.reset(rhi->newTexture(format, size, 1, QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    keptDepth.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size));
    if (!kept->create() || !keptDepth->create()) {
        kept.reset();
        keptDepth.reset();
        return nullptr;
    }
    QRhiTextureRenderTargetDescription description{QRhiColorAttachment(kept.get())};
    description.setDepthStencilBuffer(keptDepth.get());
    keptTarget.reset(rhi->newTextureRenderTarget(description, QRhiTextureRenderTarget::PreserveColorContents));
    keptPass.reset(keptTarget->newCompatibleRenderPassDescriptor());
    keptTarget->setRenderPassDescriptor(keptPass.get());
    if (!keptTarget->create()) {
        keptTarget.reset();
        kept.reset();
        return nullptr;
    }
    return keptTarget.get();
}

//=============================================================================================================

GPUDraw RhiFrameRenderer::Impl::fillDraw(const GPURect& rect, Color color)
{
    if (fillPipeline == 0) {
        GPUPipeline fill;
        fill.shader = "screen_overlay";
        fill.bindings = {{4 * sizeof(float), false}};
        fill.attributes = {{0, 0, GPUVertexFormat::Float2, 0}, {1, 0, GPUVertexFormat::Float2, 2 * sizeof(float)}};
        fill.topology = GPUTopology::TriangleStrip;
        fillPipeline = fillResources.create_pipeline(std::move(fill));
        static constexpr std::array<float, 16> kQuad = {-1.f, 1.f, 0.f, 0.f, -1.f, -1.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.f, 1.f, -1.f, 1.f, 1.f};
        fillQuad = fillResources.create_buffer(GPUBufferUsage::Vertex);
        fillResources.set_buffer_values(fillQuad, std::span<const float>(kQuad));
    }
    const std::uint32_t key = (static_cast<std::uint32_t>(color.r) << 24) | (static_cast<std::uint32_t>(color.g) << 16) | (static_cast<std::uint32_t>(color.b) << 8) | color.a;
    GpuHandle& texel = fillTexels[key];
    if (texel == 0) {
        Image pixel = Image::transparent(1, 1);
        pixel.set_pixel(0, 0, color);
        GPUTexture texture;
        texture.content = std::move(pixel);
        texture.linear_filter = false;
        texel = fillResources.create_texture(std::move(texture));
    }
    GPUDraw draw;
    draw.pipeline = fillPipeline;
    draw.vertex_buffers = {fillQuad};
    draw.count = 4;
    draw.textures = {{0, texel}};
    draw.viewport = rect;
    draw.scissor = rect;
    return draw;
}

//=============================================================================================================

void RhiFrameRenderer::render(QRhi* rhi, QRhiRenderTarget* target, QRhiCommandBuffer* cb, const GPUFrame& frame, const GPUResources& resources)
{
    Impl& d = *m_pImpl;
    if (d.rhi != rhi) {
        d.release();
        d.rhi = rhi;
    }
    d.ensureSamplers();
    d.redrawn.clear();
    const QSize size = target->pixelSize();
    const GPURect whole{0, 0, size.width(), size.height()};

    // A frame with damage is drawn into the kept texture, only where it changed, and copied to the target
    QRhiRenderTarget* drawTarget = frame.damage ? d.keptRenderTarget(target) : nullptr;
    if (drawTarget) {
        if (!d.keptValid) {
            add_damage(d.redrawn, whole);
        } else {
            for (const GPURect& rect : *frame.damage) {
                add_damage(d.redrawn, rect_intersection(rect, whole));
            }
        }
        d.keptValid = true;
        if (!d.fills) {
            d.fills = std::make_unique<Impl>();
            d.fills->prefixes = d.prefixes;
        }
        if (d.fills->rhi != rhi) {
            d.fills->release();
            d.fills->rhi = rhi;
        }
        d.fills->ensureSamplers();
    } else {
        d.keptValid = false;
        drawTarget = target;
        add_damage(d.redrawn, whole);
    }
    const bool incremental = drawTarget != target;
    QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();

    // What each pass draws: in an incremental frame, per damaged rectangle a fill where the pass clears and the
    // draws clipped to the rectangle
    struct Item
    {
        GPUDraw fill; /**< The fill, if this is one. */
        const GPUDraw* draw = nullptr;
        bool isFill = false;
        GPURect clip; /**< Pixels the draw may change. */
    };
    std::vector<std::vector<Item>> items(frame.passes.size());
    for (std::size_t p = 0; p < frame.passes.size(); ++p) {
        const GPUPass& pass = frame.passes[p];
        if (!incremental) {
            for (const GPUDraw& draw : pass.draws) {
                items[p].push_back(Item{{}, &draw, false, draw.scissor.value_or(whole)});
            }
            continue;
        }
        for (const GPURect& region : d.redrawn) {
            if (pass.clear_color) {
                Item fill;
                fill.fill = d.fillDraw(region, *pass.clear_color);
                fill.isFill = true;
                fill.clip = region;
                items[p].push_back(std::move(fill));
            }
            for (const GPUDraw& draw : pass.draws) {
                const GPURect clip = rect_intersection(draw.scissor.value_or(whole), region);
                if (clip.width > 0 && clip.height > 0) {
                    items[p].push_back(Item{{}, &draw, false, clip});
                }
            }
        }
    }

    // The uniform blocks of all draws in one dynamic buffer, each at an aligned offset
    const auto align = [rhi](quint32 blockSize) {
        const auto alignment = static_cast<quint32>(rhi->ubufAlignment());
        return (blockSize + alignment - 1) & ~(alignment - 1);
    };
    quint32 uniformBytes = 0;
    for (const std::vector<Item>& pass : items) {
        for (const Item& item : pass) {
            const GPUDraw& draw = item.isFill ? item.fill : *item.draw;
            for (const GPUUniformBlock& block : draw.uniforms) {
                uniformBytes += align(std::max<quint32>(static_cast<quint32>(block.data.size()), 16));
            }
        }
    }
    if (uniformBytes > 0 && (!d.uniforms || d.uniforms->size() < uniformBytes)) {
        d.uniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, std::max(uniformBytes * 2, 4096u)));
        if (!d.uniforms->create()) {
            d.uniforms.reset();
        }
        d.uniformsSerial = ++d.serial;
    }

    // Shader resource bindings unused in the last frame refer to replaced buffers or textures
    for (Impl* impl : {&d, d.fills.get()}) {
        if (!impl) {
            continue;
        }
        std::erase_if(impl->bindings, [](const auto& entry) {
            return !entry.second.used;
        });
        for (auto& [key, entry] : impl->bindings) {
            entry.used = false;
        }
    }

    // Upload everything and resolve the QRhi objects of the draws before the passes start
    struct Prepared
    {
        const GPUDraw* draw = nullptr;
        const GPUResources* resources = nullptr;
        GPURect clip;
        QRhiGraphicsPipeline* pipeline = nullptr;
        QRhiShaderResourceBindings* srb = nullptr;
        std::vector<QRhiCommandBuffer::DynamicOffset> offsets;
        std::vector<QRhiCommandBuffer::VertexInput> inputs;
        QRhiBuffer* indices = nullptr;
    };
    std::vector<std::vector<Prepared>> passes(frame.passes.size());
    quint32 uniformOffset = 0;
    for (std::size_t p = 0; p < frame.passes.size(); ++p) {
        for (const Item& item : items[p]) {
            Impl& impl = item.isFill ? *d.fills : d;
            const GPUResources& source = item.isFill ? d.fillResources : resources;
            const GPUDraw& draw = item.isFill ? item.fill : *item.draw;
            Prepared prepared;
            prepared.draw = &draw;
            prepared.resources = &source;
            prepared.clip = item.clip;
            std::vector<quint32> blockSizes;
            for (const GPUUniformBlock& block : draw.uniforms) {
                const auto blockSize = static_cast<quint32>(block.data.size());
                blockSizes.push_back(std::max<quint32>(blockSize, 16));
                if (d.uniforms && blockSize > 0) {
                    batch->updateDynamicBuffer(d.uniforms.get(), uniformOffset, blockSize, block.data.data());
                }
                prepared.offsets.push_back({block.binding, uniformOffset});
                uniformOffset += align(std::max<quint32>(blockSize, 16));
            }
            bool complete = !draw.uniforms.empty() ? d.uniforms != nullptr : true;
            for (const GpuHandle handle : draw.vertex_buffers) {
                QRhiBuffer* vertexBuffer = impl.buffer(handle, source, batch);
                complete = complete && vertexBuffer;
                prepared.inputs.emplace_back(vertexBuffer, 0);
            }
            if (draw.index_buffer != 0) {
                prepared.indices = impl.buffer(draw.index_buffer, source, batch);
                complete = complete && prepared.indices;
            }
            prepared.srb = complete ? impl.shaderBindings(draw, blockSizes, source, batch) : nullptr;
            prepared.pipeline = prepared.srb ? impl.pipeline(draw.pipeline, source, drawTarget, prepared.srb) : nullptr;
            if (prepared.pipeline) {
                passes[p].push_back(std::move(prepared));
            }
        }
    }

    bool inPass = false;
    for (std::size_t p = 0; p < frame.passes.size(); ++p) {
        const GPUPass& pass = frame.passes[p];
        if (!inPass || pass.clear_color) {
            if (inPass) {
                cb->endPass();
            }
            // The kept target preserves its colour; its clears are the fills
            cb->beginPass(drawTarget, to_qcolor(pass.clear_color.value_or(Color::transparent())), {1.f, 0}, batch);
            batch = nullptr;
            inPass = true;
        }
        for (const Prepared& prepared : passes[p]) {
            const GPUDraw& draw = *prepared.draw;
            cb->setGraphicsPipeline(prepared.pipeline);
            const GPURect viewport = draw.viewport.value_or(whole);
            // QRhi viewports and scissors have their origin at the bottom left
            cb->setViewport(QRhiViewport(static_cast<float>(viewport.x), static_cast<float>(size.height() - viewport.y - viewport.height),
                                         static_cast<float>(viewport.width), static_cast<float>(viewport.height)));
            const GPURect& scissor = prepared.clip;
            cb->setScissor(QRhiScissor(scissor.x, size.height() - scissor.y - scissor.height, scissor.width, scissor.height));
            cb->setShaderResources(prepared.srb, static_cast<int>(prepared.offsets.size()), prepared.offsets.data());
            if (prepared.indices) {
                const GPUBuffer* indices = prepared.resources->buffer(draw.index_buffer);
                cb->setVertexInput(0, static_cast<int>(prepared.inputs.size()), prepared.inputs.data(), prepared.indices, 0,
                                   indices->usage == GPUBufferUsage::Index16 ? QRhiCommandBuffer::IndexUInt16 : QRhiCommandBuffer::IndexUInt32);
                cb->drawIndexed(draw.count, draw.instance_count, draw.first);
            } else {
                cb->setVertexInput(0, static_cast<int>(prepared.inputs.size()), prepared.inputs.data());
                cb->draw(draw.count, draw.instance_count, draw.first);
            }
        }
    }
    if (!inPass) {
        cb->beginPass(drawTarget, to_qcolor(Color::transparent()), {1.f, 0}, batch);
    }
    cb->endPass();

    if (incremental) {
        // The target gets the whole kept frame
        const auto* textureTarget = static_cast<QRhiTextureRenderTarget*>(target);
        QRhiTexture* destination = textureTarget->description().cbeginColorAttachments()->texture();
        QRhiResourceUpdateBatch* copy = rhi->nextResourceUpdateBatch();
        copy->copyTexture(destination, d.kept.get());
        cb->resourceUpdate(copy);
    }
}

//=============================================================================================================

const std::vector<GPURect>& RhiFrameRenderer::redrawnRegions() const
{
    return m_pImpl->redrawn;
}

//=============================================================================================================

std::vector<std::string> RhiFrameRenderer::checkShaders(const GPUFrame& frame, const GPUResources& resources) const
{
    std::vector<std::string> problems;
    for (const GPUPass& pass : frame.passes) {
        for (const GPUDraw& draw : pass.draws) {
            const GPUPipeline* pipeline = resources.pipeline(draw.pipeline);
            if (!pipeline) {
                problems.emplace_back("draw without pipeline");
                continue;
            }
            const std::string& id = pipeline->shader;
            const std::pair<QShader, QShader>* stages = m_pImpl->shaderPair(pipeline->shader);
            if (!stages) {
                problems.push_back(std::format("{}: no shaders", id));
                continue;
            }
            const QShaderDescription vertex = stages->first.description();
            const QShaderDescription fragment = stages->second.description();

            // Uniform blocks of both stages by binding
            std::map<int, int> blocks;
            std::map<int, int> samplers;
            for (const QShaderDescription& description : {vertex, fragment}) {
                for (const QShaderDescription::UniformBlock& block : description.uniformBlocks()) {
                    blocks[block.binding] = block.size;
                }
                for (const QShaderDescription::InOutVariable& sampler : description.combinedImageSamplers()) {
                    samplers[sampler.binding] = 1;
                }
            }
            for (const GPUUniformBlock& block : draw.uniforms) {
                const auto found = blocks.find(block.binding);
                if (found == blocks.end()) {
                    problems.push_back(std::format("{}: no uniform block at binding {}", id, block.binding));
                } else if (found->second != static_cast<int>(block.data.size())) {
                    problems.push_back(std::format("{}: uniform block {} has {} bytes, the shader {}", id, block.binding, block.data.size(), found->second));
                }
                blocks.erase(block.binding);
            }
            for (const auto& [binding, size] : blocks) {
                problems.push_back(std::format("{}: uniform block {} not set", id, binding));
            }
            for (const GPUTextureBinding& texture : draw.textures) {
                if (samplers.erase(texture.binding) == 0) {
                    problems.push_back(std::format("{}: no sampler at binding {}", id, texture.binding));
                }
            }
            for (const auto& [binding, unused] : samplers) {
                problems.push_back(std::format("{}: sampler {} not set", id, binding));
            }

            // Vertex inputs
            std::map<int, int> inputs;
            for (const QShaderDescription::InOutVariable& input : vertex.inputVariables()) {
                // BATCHABLE shaders get an input for Qt Quick's batching that only Qt Quick feeds
                if (input.name.startsWith("_qt_")) {
                    continue;
                }
                const int components = input.type == QShaderDescription::Float ? 1
                    : input.type == QShaderDescription::Vec2                   ? 2
                    : input.type == QShaderDescription::Vec3                   ? 3
                    : input.type == QShaderDescription::Vec4                   ? 4
                                                                               : 0;
                inputs[input.location] = components;
            }
            for (const GPUVertexAttribute& attribute : pipeline->attributes) {
                const int components = attribute.format == GPUVertexFormat::Float ? 1
                    : attribute.format == GPUVertexFormat::Float2                 ? 2
                    : attribute.format == GPUVertexFormat::Float3                 ? 3
                                                                                  : 4;
                const auto found = inputs.find(attribute.location);
                if (found == inputs.end()) {
                    problems.push_back(std::format("{}: no vertex input at location {}", id, attribute.location));
                } else if (found->second != components) {
                    problems.push_back(std::format("{}: vertex input {} has {} components, the attribute {}", id, attribute.location, found->second, components));
                }
                inputs.erase(attribute.location);
            }
            for (const auto& [location, components] : inputs) {
                problems.push_back(std::format("{}: vertex input {} not fed", id, location));
            }
        }
    }
    std::sort(problems.begin(), problems.end());
    problems.erase(std::unique(problems.begin(), problems.end()), problems.end());
    return problems;
}

//=============================================================================================================

QImage RhiFrameRenderer::textureImage(GpuHandle texture) const
{
    const auto found = m_pImpl->textures.find(texture);
    return found != m_pImpl->textures.end() ? found->second.image : QImage();
}

//=============================================================================================================

void RhiFrameRenderer::releaseResources()
{
    m_pImpl->release();
}
