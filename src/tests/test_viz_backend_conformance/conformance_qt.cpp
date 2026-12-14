//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     conformance_qt.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The QRhi renderer of the conformance test (RhiFrameRenderer offscreen, Metal on macOS) and the comparison
 *           of the qsb shaders of mne_viz_qt with the glslang shaders of mne_viz_sdl.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "conformance_renderers.h"
#include "../common/spirv_reflection.h"
#include <mne/viz/backends/qt/renderer/rhiframerenderer.h>
#include <mne/viz/backends/qt/services/qttheme.h>
#include <mne/viz/backends/sdl/renderer/sdl_gpu_shaders.h>

#include <rhi/qrhi.h>
#include <rhi/qshader.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QFile>
#include <QGuiApplication>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <utility>

//=============================================================================================================

namespace
{

using mne::viz::GPUFrame;
using mne::viz::GPUFrameTarget;
using mne::viz::GPUResources;
using mne::viz::Image;
using mne::viz::qt::RhiFrameRenderer;

/** QRhi and the fonts of RhiFrameRenderer need a QGuiApplication (offscreen platform in the test). */
void ensure_application()
{
    if (QCoreApplication::instance() == nullptr) {
        static int argc = 1;
        static char name[] = "test_viz_backend_conformance";
        static char* argv[] = {name, nullptr};
        // Never destroyed: a static QGuiApplication goes after Qt's thread storage at exit, and its destructor
        // crashed in QFontCache (macOS)
        [[maybe_unused]] static auto* application = new QGuiApplication(argc, argv);
    }
    // The qsb shaders are resources of mne_viz_qt, registered when the library is loaded. Off macOS the test draws
    // nothing with it, so it uses one of its classes here: otherwise the linker (MSVC, or --as-needed on Linux) drops
    // the library and the resources are never registered
    [[maybe_unused]] const RhiFrameRenderer keepLoaded;
}

/** An offscreen QRhi target with colour and depth that the renderer draws into and reads back. */
class RhiTarget
{
public:
    explicit RhiTarget(std::unique_ptr<QRhi> rhi)
    : m_rhi(std::move(rhi))
    {
        m_renderer.addShaderPrefix(":/disp/shaders/viewers/helpers/shaders/");
        m_renderer.addShaderPrefix(":/");
    }

    ~RhiTarget()
    {
        m_renderer.releaseResources();
        m_target.reset();
        m_pass.reset();
        m_depth.reset();
        m_color.reset();
    }

    RhiTarget(const RhiTarget&) = delete;
    RhiTarget& operator=(const RhiTarget&) = delete;

    GPUFrameTarget target(int width, int height, double ratio)
    {
        const QSize size(width, height);
        if (!m_color || m_color->pixelSize() != size) {
            m_target.reset();
            m_pass.reset();
            m_color.reset(m_rhi->newTexture(QRhiTexture::RGBA8, size, 1, QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
            m_color->create();
            m_depth.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size));
            m_depth->create();
            QRhiTextureRenderTargetDescription description{QRhiColorAttachment(m_color.get())};
            description.setDepthStencilBuffer(m_depth.get());
            m_target.reset(m_rhi->newTextureRenderTarget(description));
            m_pass.reset(m_target->newCompatibleRenderPassDescriptor());
            m_target->setRenderPassDescriptor(m_pass.get());
            m_target->create();
        }
        return RhiFrameRenderer::frameTarget(m_rhi.get(), m_target.get(), ratio);
    }

    /** Draws a frame; an offscreen frame of QRhi ends when the GPU finished it. With @p image it is read back too. */
    bool draw(const GPUFrame& frame, const GPUResources& resources, Image* image = nullptr)
    {
        if (!m_target) {
            return false;
        }
        QRhiCommandBuffer* cb = nullptr;
        if (m_rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
            return false;
        }
        m_renderer.render(m_rhi.get(), m_target.get(), cb, frame, resources);
        QRhiReadbackResult result;
        if (image != nullptr) {
            QRhiResourceUpdateBatch* batch = m_rhi->nextResourceUpdateBatch();
            batch->readBackTexture(QRhiReadbackDescription(m_color.get()), &result);
            cb->resourceUpdate(batch);
        }
        if (m_rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) {
            return false;
        }
        if (image == nullptr) {
            return true;
        }
        *image = Image::transparent(result.pixelSize.width(), result.pixelSize.height());
        if (static_cast<std::size_t>(result.data.size()) == image->rgba.size()) {
            std::memcpy(image->rgba.data(), result.data.constData(), image->rgba.size());
        }
        return true;
    }

    Image render(const GPUFrame& frame, const GPUResources& resources)
    {
        Image image;
        if (!draw(frame, resources, &image)) {
            return {};
        }
        return image;
    }

    std::vector<std::string> missing_shaders(const GPUFrame& frame, const GPUResources& resources) const
    {
        return m_renderer.checkShaders(frame, resources);
    }

    void reset()
    {
        m_renderer.releaseResources();
    }

private:
    std::unique_ptr<QRhi> m_rhi;
    std::unique_ptr<QRhiTexture> m_color;
    std::unique_ptr<QRhiRenderBuffer> m_depth;
    std::unique_ptr<QRhiTextureRenderTarget> m_target;
    std::unique_ptr<QRhiRenderPassDescriptor> m_pass;
    RhiFrameRenderer m_renderer;
};

/** The qsb of a shader stage from the resources of mne_viz_qt; an invalid QShader if there is none. */
QShader load_qsb(const std::string& id, const char* stage)
{
    for (const char* prefix : {":/disp/shaders/viewers/helpers/shaders/", ":/"}) {
        QFile file(QString::fromStdString(prefix + id + "." + stage + ".qsb"));
        if (file.open(QIODevice::ReadOnly)) {
            return QShader::fromSerialized(file.readAll());
        }
    }
    return {};
}

/** A uniform block's layout without where it is bound. */
struct BlockLayout
{
    std::uint32_t size = 0;
    std::vector<std::uint32_t> offsets;
    std::vector<std::string> members;

    friend bool operator==(const BlockLayout&, const BlockLayout&) = default;
};

/** What a stage binds, keyed by the binding numbers of the GLSL source. */
struct StageResources
{
    std::string entry_point;
    int execution_model = -1;
    std::map<int, std::string> inputs;
    std::map<int, std::string> outputs;
    std::map<int, BlockLayout> uniform_blocks;
    std::set<int> samplers;
};

/**
 * The resources of a reflection: @p uniform_slots and @p sampler_slots map SDL's slots (in sets of their own) back to
 * the source's bindings; empty ones keep the bindings (the SPIR-V of qsb: set 0, the source's bindings).
 */
StageResources resources_of(const spirv_reflection::SpirvReflection& reflection, int uniform_set, std::span<const int> uniform_slots, int sampler_set,
                            std::span<const int> sampler_slots, std::vector<std::string>& problems, const std::string& where)
{
    StageResources result;
    result.entry_point = reflection.entry_point;
    result.execution_model = reflection.execution_model;
    result.inputs = reflection.inputs;
    result.outputs = reflection.outputs;
    const auto source_binding = [&](int set, int binding, int expected_set, std::span<const int> slot_bindings) {
        if (set != expected_set) {
            problems.push_back(where + ": set " + std::to_string(set) + " instead of " + std::to_string(expected_set));
        }
        if (slot_bindings.empty()) {
            return binding;
        }
        return binding >= 0 && static_cast<std::size_t>(binding) < slot_bindings.size() ? slot_bindings[static_cast<std::size_t>(binding)] : -1;
    };
    for (const spirv_reflection::SpirvUniformBlock& block : reflection.uniform_blocks) {
        result.uniform_blocks[source_binding(block.set, block.binding, uniform_set, uniform_slots)] = BlockLayout{block.size, block.offsets, block.members};
    }
    for (const auto& [set, binding] : reflection.samplers) {
        result.samplers.insert(source_binding(set, binding, sampler_set, sampler_slots));
    }
    return result;
}

} // namespace

//=============================================================================================================

std::vector<ConformanceRenderer> qt_renderers(std::vector<std::string>& skipped)
{
    ensure_application();
    std::vector<ConformanceRenderer> renderers;
#if defined(Q_OS_MACOS)
    QRhiMetalInitParams params;
    std::unique_ptr<QRhi> rhi(QRhi::create(QRhi::Metal, &params));
    if (!rhi) {
        skipped.emplace_back("qrhi metal: no Metal device");
        return renderers;
    }
    auto target = std::make_shared<RhiTarget>(std::move(rhi));
    ConformanceRenderer entry;
    entry.name = "qrhi metal";
    entry.backend = "qt";
    entry.target = [target](int width, int height, double ratio) {
        return target->target(width, height, ratio);
    };
    entry.render = [target](const GPUFrame& frame, const GPUResources& resources) {
        return target->render(frame, resources);
    };
    entry.draw = [target](const GPUFrame& frame, const GPUResources& resources) {
        return target->draw(frame, resources);
    };
    // RhiFrameRenderer rasterizes the text of figure textures with Qt's fonts: as the Qt host, the bundled families
    // of the themes (Source Sans 3, Source Code Pro) are registered with Qt, so they resolve as in the SDL renderer
    entry.set_fonts = [](const std::shared_ptr<const mne::viz::FontSource>&) {
        mne::viz::qt::register_bundled_fonts();
    };
    entry.missing_shaders = [target](const GPUFrame& frame, const GPUResources& resources) {
        return target->missing_shaders(frame, resources);
    };
    entry.reset = [target]() {
        target->reset();
    };
    renderers.push_back(std::move(entry));
#else
    skipped.emplace_back("qrhi: an offscreen QRhi with pixels is only made on macOS (Metal) here");
#endif
    return renderers;
}

//=============================================================================================================

std::vector<std::string> compare_shader_resources(std::vector<std::string>& /*skipped*/)
{
    ensure_application();
    std::vector<std::string> problems;
    for (const mne::viz::sdl::detail::SDLShaderPair& pair : mne::viz::sdl::detail::kSDLShaders) {
        const std::string id = pair.id;
        for (const bool vertex : {true, false}) {
            const char* stageName = vertex ? "vert" : "frag";
            const std::string where = id + "." + stageName;
            const mne::viz::sdl::detail::SDLShaderStage& stage = vertex ? pair.vertex : pair.fragment;
            const QShader qsb = load_qsb(id, stageName);
            const QByteArray code = qsb.shader(QShaderKey(QShader::SpirvShader, QShaderVersion(100))).shader();
            if (!qsb.isValid() || code.isEmpty() || code.size() % 4 != 0) {
                problems.push_back(where + ": no SPIR-V in the qsb of mne_viz_qt");
                continue;
            }
            std::vector<std::uint32_t> qtWords(static_cast<std::size_t>(code.size()) / 4);
            std::memcpy(qtWords.data(), code.constData(), static_cast<std::size_t>(code.size()));
            const spirv_reflection::SpirvReflection qt = spirv_reflection::reflect(qtWords);
            const spirv_reflection::SpirvReflection sdl = spirv_reflection::reflect(std::span(stage.spirv, stage.spirv_words));
            if (!qt.valid || !sdl.valid) {
                problems.push_back(where + ": unreadable SPIR-V (" + (qt.valid ? "glslang" : "qsb") + ")");
                continue;
            }
            const StageResources qtResources = resources_of(qt, 0, {}, 0, {}, problems, where + " (qsb)");
            const StageResources sdlResources =
                resources_of(sdl, vertex ? 1 : 3, std::span(stage.uniforms.data(), static_cast<std::size_t>(stage.uniform_count)), vertex ? 0 : 2,
                             std::span(stage.samplers.data(), static_cast<std::size_t>(stage.sampler_count)), problems, where + " (glslang)");
            if (qtResources.entry_point != sdlResources.entry_point || qtResources.execution_model != sdlResources.execution_model) {
                problems.push_back(where + ": entry points differ");
            }
            if (qtResources.inputs != sdlResources.inputs) {
                problems.push_back(where + ": inputs differ");
            }
            if (qtResources.outputs != sdlResources.outputs) {
                problems.push_back(where + ": outputs differ");
            }
            if (qtResources.uniform_blocks != sdlResources.uniform_blocks) {
                problems.push_back(where + ": uniform blocks differ");
            }
            if (qtResources.samplers != sdlResources.samplers) {
                problems.push_back(where + ": samplers differ");
            }
        }
    }
    return problems;
}
