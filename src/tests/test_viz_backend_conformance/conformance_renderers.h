//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     conformance_renderers.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The GPUFrame renderers the conformance test compares, as each backend of this build provides them.
 *
 * Every backend has a source file of its own (conformance_sdl.cpp, conformance_qt.cpp) or, when it is not built, an
 * empty one (conformance_sdl_none.cpp, conformance_qt_none.cpp); CMake picks them.
 */

#ifndef TEST_VIZ_BACKEND_CONFORMANCE_RENDERERS_H
#define TEST_VIZ_BACKEND_CONFORMANCE_RENDERERS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/gpu/gpu_frame.h>
#include <mne/viz/figures/font_source.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>
#include <string>
#include <vector>

/** A renderer of GPUFrames on a GPU API, without a window. */
struct ConformanceRenderer
{
    std::string name;                                                                                                  /**< E.g. "sdl metal/msl" or "qrhi metal". */
    std::string backend;                                                                                               /**< "sdl" or "qt". */
    std::function<mne::viz::GPUFrameTarget(int width, int height, double ratio)> target;                               /**< The target frames are built for, in pixels. */
    std::function<mne::viz::Image(const mne::viz::GPUFrame&, const mne::viz::GPUResources&)> render;                   /**< Draws and reads back a frame. */
    std::function<bool(const mne::viz::GPUFrame&, const mne::viz::GPUResources&)> draw;                                /**< Draws a frame and waits for the GPU, without reading it back. */
    std::function<void(std::shared_ptr<const mne::viz::FontSource>)> set_fonts;                                        /**< The fonts of text a renderer rasterizes itself, as a host gives them. */
    std::function<std::vector<std::string>(const mne::viz::GPUFrame&, const mne::viz::GPUResources&)> missing_shaders; /**< Shaders it cannot draw. */
    std::function<void()> reset;                                                                                       /**< Forgets the resources of the last producer: renderers keep GPU objects by handle. */
};

/**
 * @param[out] skipped  Why renderers of the backend are not available here, one line each.
 *
 * @return The SDL GPU renderers, one per SDL GPU driver usable on this machine.
 */
std::vector<ConformanceRenderer> sdl_renderers(std::vector<std::string>& skipped);

/**
 * @param[out] skipped  Why renderers of the backend are not available here, one line each.
 *
 * @return The QRhi renderers that run offscreen on this machine.
 */
std::vector<ConformanceRenderer> qt_renderers(std::vector<std::string>& skipped);

/**
 * Compares the resources of the precompiled SDL shaders (glslang) with those of the QRhi shaders (qsb inside
 * qt_add_shaders): entry points, inputs and outputs, uniform block layouts and samplers.
 *
 * @param[out] skipped  Why the comparison does not run here.
 *
 * @return The mismatches, one line each.
 */
std::vector<std::string> compare_shader_resources(std::vector<std::string>& skipped);

#endif // TEST_VIZ_BACKEND_CONFORMANCE_RENDERERS_H
