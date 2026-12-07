//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     backend_conformance.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The scenes every GPUFrame renderer must draw alike - one per shader of mne_viz - and the tolerances of
 *           their comparison, shared by the conformance tests of the software, SDL GPU and QRhi renderers.
 *
 * Each scene is a GPUFrame built for the target of the renderer that draws it (with its clip-space correction).
 * Textures are pixels rather than figures, so the comparison sees the shaders and the fixed-function state, not the
 * painter that rasterizes a figure. The tolerances say how much two renderers may differ and why (see Tolerance).
 */

#ifndef TESTS_COMMON_BACKEND_CONFORMANCE_H
#define TESTS_COMMON_BACKEND_CONFORMANCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/gpu/brain_frame.h>
#include <mne/viz/gpu/gpu_frame.h>
#include <mne/viz/views/trace_geometry.h>
#include <mne/viz/gpu/trace_frame.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace backend_conformance
{

/** Size of the conformance frames in pixels. */
constexpr int kWidth = 256;
constexpr int kHeight = 192;

/**
 * How much the images of two renderers may differ: a pixel differs when one of its RGBA channels differs by more than
 * channel (of 255), and at most share of the pixels may differ. why says what the differences come from.
 */
struct Tolerance
{
    int channel = 0;
    double share = 0.0;
    const char* why = "";
};

/** A producer of frames for one renderer: the frames refer to its resources. */
class Scene
{
public:
    virtual ~Scene() = default;
    virtual mne::viz::GPUFrame frame(const mne::viz::GPUFrameTarget& target) = 0;
    virtual const mne::viz::GPUResources& resources() const = 0;
};

/** A scene of the conformance list, its shaders and its tolerances. */
struct SceneSpec
{
    std::string name;                             /**< Name in the test output. */
    std::vector<std::string> shaders;             /**< The shader ids it draws with. */
    Tolerance gpu;                                /**< A GPU renderer against the software renderer. */
    Tolerance between;                            /**< Two GPU renderers against each other. */
    std::function<std::unique_ptr<Scene>()> make; /**< A new producer, one per renderer. */
};

/** How two images differ. */
struct Difference
{
    double share = 1.0;  /**< Share of the pixels with a channel beyond the tolerance. */
    int largest = 255;   /**< Largest difference of a channel. */
    double mean = 255.0; /**< Mean absolute difference of the channels. */
};

//=============================================================================================================
/**
 * @param[in] a         An image.
 * @param[in] b         Another image of the same size.
 * @param[in] channel   Largest difference of a channel that counts as equal.
 *
 * @return How they differ; everything when the sizes differ.
 */
inline Difference compare(const mne::viz::Image& a, const mne::viz::Image& b, int channel)
{
    Difference result;
    if (a.width != b.width || a.height != b.height || a.rgba.empty() || a.rgba.size() != b.rgba.size()) {
        return result;
    }
    std::size_t differing = 0;
    std::size_t sum = 0;
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
        int pixel = 0;
        for (std::size_t c = 0; c < 4; ++c) {
            const int d = std::abs(static_cast<int>(a.rgba[i + c]) - static_cast<int>(b.rgba[i + c]));
            pixel = std::max(pixel, d);
            sum += static_cast<std::size_t>(d);
        }
        largest = std::max(largest, pixel);
        if (pixel > channel) {
            ++differing;
        }
    }
    result.share = 4.0 * static_cast<double>(differing) / static_cast<double>(a.rgba.size());
    result.largest = largest;
    result.mean = static_cast<double>(sum) / static_cast<double>(a.rgba.size());
    return result;
}

//=============================================================================================================
/**
 * @param[in] image     An image.
 *
 * @return The share of its pixels that differ from its top left pixel (the clear colour of the scenes) by more
 *         than 8 in a channel, to tell a drawn scene from an empty one.
 */
inline double drawn_share(const mne::viz::Image& image)
{
    if (image.rgba.empty()) {
        return 0.0;
    }
    std::size_t drawn = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
        for (std::size_t c = 0; c < 4; ++c) {
            if (std::abs(static_cast<int>(image.rgba[i + c]) - static_cast<int>(image.rgba[c])) > 8) {
                ++drawn;
                break;
            }
        }
    }
    return 4.0 * static_cast<double>(drawn) / static_cast<double>(image.rgba.size());
}

namespace detail
{

using mne::viz::BrainFrameBuilder;
using mne::viz::BrainSurfaceStreams;
using mne::viz::Color;
using mne::viz::GPUFrame;
using mne::viz::GPUFrameTarget;
using mne::viz::GPURect;
using mne::viz::GPUResources;
using mne::viz::Image;

/** An icosphere with the vertex streams of a brain surface; colours from a function of the unit normal. */
struct Sphere
{
    std::vector<float> geometry;
    std::vector<std::uint32_t> colors;
    std::vector<std::uint32_t> annotations;
    std::vector<std::uint32_t> indices;

    Sphere(float radius, int levels, const std::function<std::uint32_t(const Eigen::Vector3f&)>& color)
    {
        const float t = (1.f + std::sqrt(5.f)) / 2.f;
        std::vector<Eigen::Vector3f> points = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
        std::vector<std::array<std::uint32_t, 3>> faces = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
        for (int level = 0; level < levels; ++level) {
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
            colors.push_back(color(n));
            // Two annotation regions, left and right
            annotations.push_back(n.x() < 0.f ? 0xff2080e0u : 0xff30c060u);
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

    /** The shape of instanced glyphs: positions and normals of the vertices. */
    mne::viz::GPUStreamView vertices() const
    {
        return {std::as_bytes(std::span(geometry)), 1};
    }
};

inline std::uint32_t rgba(float r, float g, float b, float a)
{
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.f, 1.f) * 255.f));
    };
    return byte(r) | (byte(g) << 8) | (byte(b) << 16) | (byte(a) << 24);
}

/** A curvature grey in alpha and a warm colour in RGB. */
inline std::uint32_t curvature_color(const Eigen::Vector3f& n)
{
    return rgba(0.55f + 0.4f * n.x(), 0.5f, 0.42f, 0.45f + 0.35f * std::sin(5.f * n.y()) * std::cos(4.f * n.x()));
}

/** Source estimate colours: a smooth blob of activity on a grey ground. */
inline std::uint32_t data_color(const Eigen::Vector3f& n)
{
    const float activity = std::exp(-8.f * (n - Eigen::Vector3f(0.3f, 0.4f, 0.85f).normalized()).squaredNorm());
    return rgba(0.5f + 0.5f * activity, 0.5f + 0.3f * activity - 0.2f * activity * activity, 0.5f - 0.4f * activity, 0.6f);
}

/** Projection, view and camera of the scenes: OpenGL clip space, looking at the origin. */
struct View
{
    Eigen::Matrix4f pv = Eigen::Matrix4f::Identity();
    Eigen::Vector3f eye = Eigen::Vector3f::Zero();
};

inline View camera(const GPUFrameTarget& target)
{
    const float aspect = static_cast<float>(target.pixel_width) / static_cast<float>(target.pixel_height);
    const float fovY = 45.f * std::numbers::pi_v<float> / 180.f;
    const float nearPlane = 0.01f;
    const float farPlane = 10.f;
    const float f = 1.f / std::tan(fovY / 2.f);
    Eigen::Matrix4f projection = Eigen::Matrix4f::Zero();
    projection(0, 0) = f / aspect;
    projection(1, 1) = f;
    projection(2, 2) = (farPlane + nearPlane) / (nearPlane - farPlane);
    projection(2, 3) = 2.f * farPlane * nearPlane / (nearPlane - farPlane);
    projection(3, 2) = -1.f;
    View view;
    view.eye = Eigen::Vector3f(0.06f, 0.08f, 0.3f);
    const Eigen::Vector3f forward = (-view.eye).normalized();
    const Eigen::Vector3f right = forward.cross(Eigen::Vector3f::UnitY()).normalized();
    const Eigen::Vector3f up = right.cross(forward);
    Eigen::Matrix4f look = Eigen::Matrix4f::Identity();
    look.block<1, 3>(0, 0) = right.transpose();
    look.block<1, 3>(1, 0) = up.transpose();
    look.block<1, 3>(2, 0) = -forward.transpose();
    look(0, 3) = -right.dot(view.eye);
    look(1, 3) = -up.dot(view.eye);
    look(2, 3) = forward.dot(view.eye);
    view.pv = target.clip_correction * projection * look;
    return view;
}

inline void copy_matrix(const Eigen::Matrix4f& m, float* out)
{
    std::copy(m.data(), m.data() + 16, out);
}

inline mne::viz::BrainSurfaceUniforms surface_uniforms(const View& view, const Eigen::Matrix4f& model = Eigen::Matrix4f::Identity())
{
    mne::viz::BrainSurfaceUniforms u;
    copy_matrix(view.pv * model, u.mvp);
    // The camera in model space: the models only translate
    const Eigen::Vector3f eye = view.eye - model.block<3, 1>(0, 3);
    std::copy(eye.data(), eye.data() + 3, u.camera_pos);
    const Eigen::Vector3f light = (view.eye + Eigen::Vector3f(0.1f, 0.15f, 0.f)).normalized();
    std::copy(light.data(), light.data() + 3, u.light_dir);
    return u;
}

inline Eigen::Matrix4f translation(float x, float y, float z)
{
    return Eigen::Affine3f(Eigen::Translation3f(x, y, z)).matrix();
}

/** Smooth test pixels: no edges sharper than the texel grid, so filtering precision stays small. */
inline Image smooth_image(int width, int height, const std::function<Color(float, float)>& pixel)
{
    Image image = Image::transparent(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            image.set_pixel(x, y, pixel((static_cast<float>(x) + 0.5f) / static_cast<float>(width), (static_cast<float>(y) + 0.5f) / static_cast<float>(height)));
        }
    }
    return image;
}

inline std::uint8_t to_byte(float v)
{
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.f, 1.f) * 255.f));
}

/** A video frame: soft colour bands. */
inline Image video_image()
{
    return smooth_image(160, 120, [](float u, float v) {
        const float pi = std::numbers::pi_v<float>;
        return Color{to_byte(0.5f + 0.45f * std::sin(2.f * pi * u)), to_byte(0.5f + 0.45f * std::cos(2.f * pi * v)),
                     to_byte(0.3f + 0.4f * u * v), 255};
    });
}

/** A depth frame: a bowl, near (1) at the rim and far (0) in the middle. */
inline Image depth_image()
{
    return smooth_image(64, 64, [](float u, float v) {
        const float r = std::hypot(u - 0.5f, v - 0.5f) * 2.f;
        const std::uint8_t d = to_byte(std::clamp(0.2f + 0.8f * r * r, 0.f, 1.f));
        return Color{d, d, d, 255};
    });
}

/** An MRI slice: rings of intensity that fade towards the edge, dark (discarded) corners. */
inline Image slice_image()
{
    return smooth_image(128, 128, [](float u, float v) {
        const float r = std::hypot(u - 0.5f, v - 0.5f) * 2.f;
        const std::uint8_t i = to_byte((0.55f + 0.35f * std::cos(9.f * r)) * std::clamp(1.3f - r, 0.f, 1.f));
        return Color{i, i, i, 255};
    });
}

/** A brain scene: a BrainFrameBuilder and what it draws for a target. */
class BrainScene : public Scene
{
public:
    using Painter = std::function<void(BrainFrameBuilder&, const GPUFrameTarget&, const View&)>;

    explicit BrainScene(Painter painter, Color clear = Color{24, 26, 34, 255})
    : m_painter(std::move(painter))
    , m_clear(clear)
    {
    }

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        m_builder.begin(target, m_clear);
        m_painter(m_builder, target, camera(target));
        return m_builder.finish();
    }

    const GPUResources& resources() const override
    {
        return m_builder.resources();
    }

private:
    BrainFrameBuilder m_builder;
    Painter m_painter;
    Color m_clear;
};

/** The pane of the whole target. */
inline GPURect pane(const GPUFrameTarget& target)
{
    return GPURect{0, 0, target.pixel_width, target.pixel_height};
}

/** Traces as line strips (channeldata) under an overlay with second lines (overlay), as a trace view draws them. */
class TraceScene : public Scene
{
public:
    TraceScene()
    {
        mne::viz::GPUPipeline traces;
        traces.shader = "channeldata";
        traces.bindings = {{2 * sizeof(float), false}};
        traces.attributes = {{0, 0, mne::viz::GPUVertexFormat::Float2, 0}};
        traces.topology = mne::viz::GPUTopology::LineStrip;
        traces.blend = mne::viz::GPUBlend::Alpha;
        m_tracePipeline = m_resources.create_pipeline(std::move(traces));

        mne::viz::GPUPipeline overlay;
        overlay.shader = "overlay";
        overlay.bindings = {{4 * sizeof(float), false}};
        overlay.attributes = {{0, 0, mne::viz::GPUVertexFormat::Float2, 0}, {1, 0, mne::viz::GPUVertexFormat::Float2, 2 * sizeof(float)}};
        overlay.topology = mne::viz::GPUTopology::TriangleStrip;
        overlay.blend = mne::viz::GPUBlend::Alpha;
        m_overlayPipeline = m_resources.create_pipeline(std::move(overlay));

        static constexpr std::array<float, 16> kQuad = {-1.f, -1.f, 0.f, 1.f, -1.f, 1.f, 0.f, 0.f, 1.f, -1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 0.f};
        m_quad = m_resources.create_buffer(mne::viz::GPUBufferUsage::Vertex);
        m_resources.set_buffer_values(m_quad, std::span<const float>(kQuad));

        // Six channels of 400 samples: sines of rising frequency, the last one clipping
        for (int channel = 0; channel < 6; ++channel) {
            std::vector<float> xy;
            xy.reserve(800);
            for (int sample = 0; sample < 400; ++sample) {
                const float t = static_cast<float>(sample) / 100.f;
                const float amplitude = channel == 5 ? 2.4f : 0.8f;
                xy.push_back(static_cast<float>(sample));
                xy.push_back(amplitude * std::sin(2.f * std::numbers::pi_v<float> * (1.f + static_cast<float>(channel)) * t * 0.5f));
            }
            m_channels.push_back(m_resources.create_buffer(mne::viz::GPUBufferUsage::Vertex));
            m_resources.set_buffer_values(m_channels.back(), std::span<const float>(xy));
        }
        // Annotation bands and an event line of an overlay texture twice the view width
        m_overlay = m_resources.create_texture(mne::viz::GPUTexture{smooth_image(512, 4, [](float u, float) {
            const float band = std::clamp(1.f - std::abs(u - 0.62f) * 12.f, 0.f, 1.f);
            const float event = std::clamp(1.f - std::abs(u - 0.31f) * 160.f, 0.f, 1.f);
            return Color{to_byte(0.2f + 0.7f * event), to_byte(0.6f * band), to_byte(0.9f * band), to_byte(0.35f * band + 0.8f * event)};
        })});
    }

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        GPUFrame frame;
        frame.pixel_width = target.pixel_width;
        frame.pixel_height = target.pixel_height;
        frame.device_pixel_ratio = target.device_pixel_ratio;
        mne::viz::GPUPass& pass = frame.passes.emplace_back();
        pass.clear_color = Color{250, 250, 252, 255};
        pass.clear_depth = false;
        const auto width = static_cast<float>(target.pixel_width);
        constexpr std::array<std::array<float, 4>, 6> kColors = {{{0.1f, 0.2f, 0.6f, 1.f}, {0.0f, 0.45f, 0.2f, 1.f}, {0.55f, 0.1f, 0.4f, 1.f}, {0.1f, 0.1f, 0.1f, 1.f}, {0.6f, 0.35f, 0.f, 0.8f}, {0.f, 0.f, 0.f, 1.f}}};
        for (std::size_t channel = 0; channel < m_channels.size(); ++channel) {
            mne::viz::TraceUniforms u;
            std::copy(kColors[channel].begin(), kColors[channel].end(), u.color);
            u.first_sample = 1000.f;
            u.scroll_sample = 1010.f;
            u.samples_per_pixel = 1.5f;
            u.view_width = width;
            u.view_height = static_cast<float>(target.pixel_height);
            u.channel_y_range = 2.f / 6.f;
            u.channel_y_center = 1.f - u.channel_y_range * (static_cast<float>(channel) + 0.5f);
            u.amplitude_max = 1.f;
            u.show_clipping = 1.f;
            mne::viz::GPUDraw draw;
            draw.pipeline = m_tracePipeline;
            draw.vertex_buffers = {m_channels[channel]};
            draw.count = 400;
            draw.set_uniforms(0, u);
            pass.draws.push_back(std::move(draw));
        }
        mne::viz::TraceOverlayUniforms overlay;
        overlay.scroll_sample = 1010.f;
        overlay.samples_per_pixel = 1.5f;
        overlay.view_width = width;
        overlay.sfreq = 100.f;
        overlay.first_file_sample = 1000.f;
        overlay.grid_enabled = 1.f;
        overlay.overlay_first_sample = 1010.f - width * 1.5f * 0.5f;
        overlay.overlay_total_samples = width * 1.5f * 2.f;
        mne::viz::GPUDraw draw;
        draw.pipeline = m_overlayPipeline;
        draw.vertex_buffers = {m_quad};
        draw.count = 4;
        draw.set_uniforms(2, overlay);
        draw.textures = {{1, m_overlay}};
        pass.draws.push_back(std::move(draw));
        return frame;
    }

    const GPUResources& resources() const override
    {
        return m_resources;
    }

private:
    GPUResources m_resources;
    mne::viz::GpuHandle m_tracePipeline = 0;
    mne::viz::GpuHandle m_overlayPipeline = 0;
    mne::viz::GpuHandle m_quad = 0;
    mne::viz::GpuHandle m_overlay = 0;
    std::vector<mne::viz::GpuHandle> m_channels;
};

/** Spheres share their streams across the scenes of one renderer. */
inline const Sphere& head_sphere()
{
    static const Sphere sphere(0.05f, 4, curvature_color);
    return sphere;
}

inline const Sphere& data_sphere()
{
    static const Sphere sphere(0.05f, 4, data_color);
    return sphere;
}

inline const Sphere& glyph()
{
    static const Sphere sphere(1.f, 2, curvature_color);
    return sphere;
}

/** Two overlapping spheres with depth, drawn with a surface shader. */
inline std::unique_ptr<Scene> spheres(mne::viz::BrainShader shader, std::function<void(mne::viz::BrainSurfaceUniforms&, int)> adjust)
{
    return std::make_unique<BrainScene>([shader, adjust](BrainFrameBuilder& builder, const GPUFrameTarget& target, const View& view) {
        for (int i = 0; i < 2; ++i) {
            const Eigen::Matrix4f model = translation(i == 0 ? -0.03f : 0.03f, 0.f, i == 0 ? -0.02f : 0.02f);
            mne::viz::BrainSurfaceUniforms u = surface_uniforms(view, model);
            adjust(u, i);
            builder.draw_surface(static_cast<std::uint64_t>(i + 1), head_sphere().streams(), shader, u, pane(target));
        }
    });
}

/** Instanced glyphs on a ring, one selected. */
inline std::unique_ptr<Scene> glyphs(mne::viz::BrainShader shader)
{
    return std::make_unique<BrainScene>([shader](BrainFrameBuilder& builder, const GPUFrameTarget& target, const View& view) {
        static const std::vector<float> instances = [] {
            std::vector<float> values;
            values.reserve(8 * 21);
            for (int i = 0; i < 8; ++i) {
                const float angle = 2.f * std::numbers::pi_v<float> * static_cast<float>(i) / 8.f;
                const float scale = 0.011f + 0.003f * static_cast<float>(i % 3);
                Eigen::Matrix4f model = translation(0.05f * std::cos(angle), 0.035f * std::sin(angle), 0.01f * std::sin(2.f * angle));
                model.block<3, 3>(0, 0) *= scale;
                model.block<3, 3>(0, 0) = model.block<3, 3>(0, 0) * Eigen::Vector3f(1.f, 1.f, i % 2 == 0 ? 2.5f : 1.f).asDiagonal();
                values.insert(values.end(), model.data(), model.data() + 16);
                values.insert(values.end(), {0.2f + 0.1f * static_cast<float>(i), 0.8f - 0.08f * static_cast<float>(i), 0.6f, 1.f, i == 3 ? 1.f : 0.f});
            }
            return values;
        }();
        mne::viz::BrainInstancedStreams streams;
        streams.vertices = glyph().vertices();
        streams.instances = {std::as_bytes(std::span(instances)), 1};
        streams.indices = {std::as_bytes(std::span(glyph().indices)), 1};
        streams.index_count = static_cast<std::uint32_t>(glyph().indices.size());
        streams.instance_count = 8;
        mne::viz::BrainInstanceUniforms u;
        copy_matrix(view.pv, u.mvp);
        std::copy(view.eye.data(), view.eye.data() + 3, u.camera_pos);
        const Eigen::Vector3f light = view.eye.normalized();
        std::copy(light.data(), light.data() + 3, u.light_dir);
        builder.draw_instanced(1, streams, shader, u, pane(target));
    });
}

/** A video decal on a sphere, with or without the relief of a depth frame. */
inline std::unique_ptr<Scene> decal(bool relief)
{
    return std::make_unique<BrainScene>([relief](BrainFrameBuilder& builder, const GPUFrameTarget& target, const View& view) {
        static const Image video = video_image();
        static const Image depth = depth_image();
        builder.draw_surface(1, head_sphere().streams(), mne::viz::BrainShader::Standard, surface_uniforms(view), pane(target));
        mne::viz::BrainVideoDecalUniforms u;
        copy_matrix(view.pv, u.mvp);
        const Eigen::Vector3f focus = Eigen::Vector3f(0.15f, 0.2f, 1.f).normalized() * 0.05f;
        const Eigen::Vector3f n = focus.normalized();
        const Eigen::Vector3f axisU = Eigen::Vector3f::UnitY().cross(n).normalized();
        const Eigen::Vector3f axisV = n.cross(axisU);
        const float aspect = 4.f / 3.f;
        std::copy(focus.data(), focus.data() + 3, u.focus_and_size);
        u.focus_and_size[3] = 0.06f;
        std::copy(axisU.data(), axisU.data() + 3, u.axis_u_and_opacity);
        u.axis_u_and_opacity[3] = 0.95f;
        std::copy(axisV.data(), axisV.data() + 3, u.axis_v_and_offset);
        u.axis_v_and_offset[3] = 0.0004f;
        std::copy(n.data(), n.data() + 3, u.axis_n_and_depth);
        u.axis_n_and_depth[3] = 0.03f;
        std::copy(view.eye.data(), view.eye.data() + 3, u.camera_pos_and_aspect);
        u.camera_pos_and_aspect[3] = aspect;
        u.depth_params[0] = 1.f;
        u.depth_params[2] = 1.f;
        builder.draw_video_decal(1, head_sphere().streams(), 7, {&video, 1}, relief ? mne::viz::BrainTextureView{&depth, 1} : mne::viz::BrainTextureView{}, u,
                                 pane(target));
    });
}

/** A textured quad facing +z at depth z, as four strip corners of position and texture coordinates. */
inline std::array<float, 20> quad(float half_width, float half_height, float z)
{
    return {-half_width, half_height, z, 0.f, 0.f, -half_width, -half_height, z, 0.f, 1.f, half_width, half_height, z, 1.f, 0.f, half_width, -half_height, z, 1.f, 1.f};
}

} // namespace detail

//=============================================================================================================
/**
 * @return The conformance scenes: every shader of mne_viz, with the fixed-function state its views use.
 */
inline const std::vector<SceneSpec>& scenes()
{
    using namespace detail;
    using mne::viz::BrainShader;
    // Why renderers differ, by cause (measured on Metal: SDL and QRhi draw the same bytes; the software renderer differs
    // in one edge pixel of a surface scene and on the lines of the traces)
    constexpr const char* kSurface = "edge pixels: each API rasterizes silhouettes with its own fill rule and sub-pixel precision (the software "
                                     "renderer samples pixel centres), so a pixel on an edge may show the surface or the background; inside, GPUs "
                                     "evaluate pow/normalize with their own precision and round every blend to 8 bits, 1-2 of 255";
    constexpr const char* kLines = "one-pixel lines: the software renderer steps through pixel centres, Metal, Vulkan and Direct3D rasterize lines "
                                   "with their diamond-exit rules, so a line may move by one pixel where it crosses a pixel boundary";
    constexpr const char* kFilter = "texture filtering: GPU bilinear weights have 8 bits of sub-texel precision and the overlay maps texel centres "
                                    "to pixel centres, so nothing may differ by more than 2 of 255";
    static const std::vector<SceneSpec> list = {
        {"traces", {"channeldata", "overlay"}, {4, 0.03, kLines}, {4, 0.03, kLines}, [] { return std::make_unique<TraceScene>(); }},
        {"screen_overlay",
         {"screen_overlay"},
         {2, 0.0, kFilter},
         {2, 0.0, kFilter},
         [] {
             return std::make_unique<BrainScene>([](BrainFrameBuilder& builder, const GPUFrameTarget& target, const View&) {
                 builder.draw_overlay(smooth_image(target.pixel_width, target.pixel_height, [](float u, float v) {
                     return Color{to_byte(u), to_byte(0.3f + 0.5f * v), to_byte(1.f - u), to_byte(0.25f + 0.7f * u * (1.f - v))};
                 }));
             });
         }},
        {"standard", {"standard"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] {
             return spheres(BrainShader::Standard, [](mne::viz::BrainSurfaceUniforms& u, int i) {
                 // Curvature on the first, annotations with a highlighted region and selection on the second
                 if (i == 1) {
                     u.overlay_mode = 1.f;
                     u.label_active = 1.f;
                     u.selected_label[0] = 0x30 / 255.f;
                     u.selected_label[1] = 0xc0 / 255.f;
                     u.selected_label[2] = 0x60 / 255.f;
                     u.selected_label[3] = 1.f;
                     u.is_selected = 1.f;
                 }
             });
         }},
        {"anatomical", {"anatomical"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] {
             return spheres(BrainShader::Anatomical, [](mne::viz::BrainSurfaceUniforms& u, int i) {
                 u.tissue_type = i == 0 ? 1.f : 2.f;
                 u.is_selected = i == 1 ? 1.f : 0.f;
             });
         }},
        {"holographic", {"holographic"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] {
             return spheres(BrainShader::Holographic, [](mne::viz::BrainSurfaceUniforms& u, int i) {
                 u.overlay_mode = i == 0 ? 0.f : 1.f;
             });
         }},
        {"channeldata_on_surface", {"standard"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] {
             return std::make_unique<BrainScene>([](BrainFrameBuilder& builder, const GPUFrameTarget& target, const View& view) {
                 mne::viz::BrainSurfaceUniforms u = surface_uniforms(view);
                 u.overlay_mode = 3.f;
                 builder.draw_surface(1, data_sphere().streams(), BrainShader::Standard, u, pane(target));
             });
         }},
        {"shownormals", {"shownormals"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] {
             return spheres(BrainShader::ShowNormals, [](mne::viz::BrainSurfaceUniforms&, int) {});
         }},
        {"electrode", {"electrode"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] { return glyphs(BrainShader::Electrode); }},
        {"dipole", {"dipole"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] { return glyphs(BrainShader::Dipole); }},
        {"slice", {"slice", "standard"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] {
             return std::make_unique<BrainScene>([](BrainFrameBuilder& builder, const GPUFrameTarget& target, const View& view) {
                 static const Image image = slice_image();
                 builder.draw_surface(1, head_sphere().streams(), BrainShader::Standard, surface_uniforms(view, translation(0.02f, 0.f, -0.01f)), pane(target));
                 mne::viz::BrainSliceUniforms u;
                 copy_matrix(view.pv, u.mvp);
                 u.opacity = 0.9f;
                 u.window_center = 0.45f;
                 u.window_width = 0.8f;
                 const std::array<float, 20> corners = quad(0.07f, 0.07f, 0.f);
                 builder.draw_slice(2, {&image, 1}, std::span<const float, 20>(corners), u, pane(target));
             });
         }},
        {"video_overlay", {"video_overlay", "standard"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] {
             return std::make_unique<BrainScene>([](BrainFrameBuilder& builder, const GPUFrameTarget& target, const View& view) {
                 static const Image video = video_image();
                 builder.draw_surface(1, head_sphere().streams(), BrainShader::Standard, surface_uniforms(view), pane(target));
                 mne::viz::BrainVideoBillboardUniforms u;
                 copy_matrix(view.pv, u.mvp);
                 u.opacity = 0.9f;
                 const std::array<float, 20> corners = quad(0.035f, 0.035f, 0.06f);
                 builder.draw_video_billboard(2, 3, {&video, 1}, std::span<const float, 20>(corners), u, pane(target));
             });
         }},
        {"video_decal", {"video_decal", "standard"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] { return decal(false); }},
        {"video_decal_depth", {"video_decal_depth", "standard"}, {4, 0.001, kSurface}, {4, 0.001, kSurface}, [] { return decal(true); }},
    };
    return list;
}

} // namespace backend_conformance

#endif // TESTS_COMMON_BACKEND_CONFORMANCE_H
